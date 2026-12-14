#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#include "miniaudio.h"
#include "audio_engine.h"
#include "equalizer_dsp.h"
#include "sample_rate_dsp.h"
#include "plugin_ipc.h"
#include "SoundTouch.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

struct AudioEngine::Impl {
    ma_device device{};
    bool initialized = false;
    std::atomic<bool> completionPosted{false};
    soundtouch::SoundTouch timePitch;
    Studio::Stream studio;
    Studio::Params studioParams=Studio::defaults();
    std::vector<float> inputBuffer = std::vector<float>(4096 * 2);
    size_t sourcePosition = 0;
    bool inputFinished = false;
    bool appliedGeneralBypass = false;
    bool appliedEqBypass = false;
    bool appliedEqActive = false;
    bool appliedEchoBypass = false;
    bool appliedReverbBypass = false;
    bool appliedEchoActive = false;
    bool appliedReverbActive = false;
    float appliedSpeed = 1.0f;
    float appliedPitch = 0.0f;
    float appliedResampleRate = 48000.0f;
    float appliedPlaybackRate = 48000.0f;
    TenBandEqualizer equalizer;
    std::vector<float> echoBuffer = std::vector<float>(48000 * 2);
    size_t echoWrite = 0;
    std::vector<float> reverbA = std::vector<float>(1493 * 2);
    std::vector<float> reverbB = std::vector<float>(2111 * 2);
    size_t reverbWriteA = 0, reverbWriteB = 0;
    float reverbDamped[2]{};
    struct PluginConnection {
        std::wstring session;
        HANDLE mapping = nullptr;
        HANDLE request = nullptr;
        HANDLE response = nullptr;
        PluginIpc::SharedBlock* shared = nullptr;
        ~PluginConnection(){if(shared)UnmapViewOfFile(shared);if(response)CloseHandle(response);if(request)CloseHandle(request);if(mapping)CloseHandle(mapping);}
    };
    using PluginChain = std::vector<std::shared_ptr<PluginConnection>>;
    std::shared_ptr<const PluginChain> plugins = std::make_shared<const PluginChain>();
    std::mutex pluginMutex;

    Impl() {
        timePitch.setSampleRate(48000);
        timePitch.setChannels(2);
        timePitch.setSetting(SETTING_USE_QUICKSEEK, 1);
        timePitch.setSetting(SETTING_SEQUENCE_MS, 24);
        timePitch.setSetting(SETTING_SEEKWINDOW_MS, 10);
        timePitch.setSetting(SETTING_OVERLAP_MS, 6);
    }
};

namespace {
void DataCallback(ma_device* device, void* output, const void*, ma_uint32 frames) {
    auto* engine = static_cast<AudioEngine*>(device->pUserData);
    engine->render(static_cast<float*>(output), frames);
}
}

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {}
AudioEngine::~AudioEngine() { stop(); detachPluginPreview(); }

bool AudioEngine::attachPluginPreview(const std::wstring& sessionName) {
    if (!impl_ || sessionName.empty()) return false;
    auto connection=std::make_shared<Impl::PluginConnection>();connection->session=sessionName;
    connection->mapping=OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,PluginIpc::MappingName(sessionName).c_str());if(!connection->mapping)return false;
    connection->shared=static_cast<PluginIpc::SharedBlock*>(MapViewOfFile(connection->mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(PluginIpc::SharedBlock)));
    connection->request=OpenEventW(EVENT_MODIFY_STATE|SYNCHRONIZE,FALSE,PluginIpc::RequestEventName(sessionName).c_str());
    connection->response=OpenEventW(EVENT_MODIFY_STATE|SYNCHRONIZE,FALSE,PluginIpc::ResponseEventName(sessionName).c_str());
    if(!connection->shared||!connection->request||!connection->response||connection->shared->magic!=PluginIpc::kMagic||connection->shared->version!=PluginIpc::kVersion)return false;
    std::lock_guard lock(impl_->pluginMutex);auto current=std::atomic_load_explicit(&impl_->plugins,std::memory_order_acquire);Impl::PluginChain updated=*current;
    if(std::any_of(updated.begin(),updated.end(),[&](const auto& item){return item->session==sessionName;}))return true;
    updated.push_back(std::move(connection));std::atomic_store_explicit(&impl_->plugins,std::shared_ptr<const Impl::PluginChain>(std::make_shared<Impl::PluginChain>(std::move(updated))),std::memory_order_release);
    return true;
}

void AudioEngine::detachPluginPreview(const std::wstring& sessionName) {
    if (!impl_) return;
    std::lock_guard lock(impl_->pluginMutex);auto current=std::atomic_load_explicit(&impl_->plugins,std::memory_order_acquire);Impl::PluginChain updated;
    if(!sessionName.empty())for(const auto& item:*current)if(item->session!=sessionName)updated.push_back(item);
    std::atomic_store_explicit(&impl_->plugins,std::shared_ptr<const Impl::PluginChain>(std::make_shared<Impl::PluginChain>(std::move(updated))),std::memory_order_release);
}

bool AudioEngine::pluginPreviewActive() const {
    if(!impl_)return false;auto plugins=std::atomic_load_explicit(&impl_->plugins,std::memory_order_acquire);return std::any_of(plugins->begin(),plugins->end(),[](const auto& item){return item->shared&&InterlockedCompareExchange(&item->shared->state,0,0)==PluginIpc::Editing;});
}

bool AudioEngine::play(AudioDocument* document, size_t start, size_t end, HWND notify) {
    stop();
    if (!document || document->samples.empty()) return false;
    doc_ = document;
    notify_ = notify;
    position_ = static_cast<double>(start);
    end_ = std::min(end ? end : document->frames(), document->frames());
    if (position_.load() >= static_cast<double>(end_)) position_ = 0.0;
    std::array<float, EQ_BAND_COUNT> eqGains{};for(int band=0;band<EQ_BAND_COUNT;++band)eqGains[band]=fx.eqBandDb[band].load(std::memory_order_relaxed);impl_->equalizer.reset(eqGains,fx.eqMaster.load(std::memory_order_relaxed),48000);
    std::fill(impl_->echoBuffer.begin(), impl_->echoBuffer.end(), 0.0f);impl_->echoWrite=0;
    std::fill(impl_->reverbA.begin(), impl_->reverbA.end(), 0.0f);std::fill(impl_->reverbB.begin(), impl_->reverbB.end(), 0.0f);impl_->reverbWriteA=impl_->reverbWriteB=0;std::memset(impl_->reverbDamped,0,sizeof(impl_->reverbDamped));
    impl_->timePitch.clear();
    impl_->studio.reset();
    impl_->sourcePosition = static_cast<size_t>(position_.load());
    impl_->inputFinished = false;
    impl_->appliedGeneralBypass = fx.generalBypass.load(std::memory_order_relaxed);
    impl_->appliedEqBypass = fx.eqBypass.load(std::memory_order_relaxed);
    impl_->appliedEqActive = !impl_->appliedEqBypass && fx.eqMaster.load(std::memory_order_relaxed)>0.000001f && std::any_of(eqGains.begin(),eqGains.end(),[](float gain){return std::abs(gain)>0.000001f;});
    impl_->appliedEchoBypass = fx.echoBypass.load(std::memory_order_relaxed);
    impl_->appliedReverbBypass = fx.reverbBypass.load(std::memory_order_relaxed);
    impl_->appliedEchoActive = !impl_->appliedEchoBypass && fx.echoMix.load(std::memory_order_relaxed) > 0.000001f;
    impl_->appliedReverbActive = !impl_->appliedReverbBypass && fx.reverbMix.load(std::memory_order_relaxed) > 0.000001f;
    impl_->appliedSpeed = impl_->appliedGeneralBypass ? 1.0f : std::clamp(fx.speed.load(std::memory_order_relaxed), 0.5f, 2.0f);
    impl_->appliedPitch = impl_->appliedGeneralBypass ? 0.0f : std::clamp(fx.pitch.load(std::memory_order_relaxed), -12.0f, 12.0f);
    impl_->appliedResampleRate = impl_->appliedGeneralBypass ? 48000.0f : std::clamp(fx.resampleRateHz.load(std::memory_order_relaxed), 8000.0f, 96000.0f);
    impl_->appliedPlaybackRate = impl_->appliedGeneralBypass ? 48000.0f : std::clamp(fx.playbackRateHz.load(std::memory_order_relaxed), 8000.0f, 96000.0f);
    impl_->timePitch.setTempo(impl_->appliedSpeed);
    impl_->timePitch.setPitchSemiTones(impl_->appliedPitch);
    impl_->timePitch.setRate(impl_->appliedPlaybackRate / 48000.0f);
    impl_->completionPosted = false;

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = 48000;
    config.periodSizeInFrames = 256;
    config.periods = 3;
    config.performanceProfile = ma_performance_profile_low_latency;
    config.dataCallback = DataCallback;
    config.pUserData = this;
    config.noPreSilencedOutputBuffer = MA_FALSE;

    if (ma_device_init(nullptr, &config, &impl_->device) != MA_SUCCESS) return false;
    impl_->initialized = true;
    playing_ = true;
    paused_ = false;
    if (ma_device_start(&impl_->device) != MA_SUCCESS) {
        playing_ = false;
        ma_device_uninit(&impl_->device);
        impl_->initialized = false;
        return false;
    }
    return true;
}

void AudioEngine::stop() {
    playing_ = false;
    paused_ = false;
    if (impl_ && impl_->initialized) {
        ma_device_stop(&impl_->device);
        ma_device_uninit(&impl_->device);
        impl_->initialized = false;
    }
}

void AudioEngine::pause() { if (playing_) paused_ = true; }
void AudioEngine::resume() { if (playing_) paused_ = false; }

void AudioEngine::seek(size_t position, size_t end) {
    if (!playing_ || !paused_ || !doc_ || doc_->samples.empty()) return;
    const size_t total = doc_->frames();
    end_ = std::min(end ? end : total, total);
    position_.store(static_cast<double>(std::min(position, end_)), std::memory_order_relaxed);
    impl_->timePitch.clear();
    impl_->studio.reset();
    impl_->sourcePosition = static_cast<size_t>(position_.load(std::memory_order_relaxed));
    impl_->inputFinished = false;
    impl_->completionPosted = false;
    std::array<float, EQ_BAND_COUNT> eqGains{};for(int band=0;band<EQ_BAND_COUNT;++band)eqGains[band]=fx.eqBandDb[band].load(std::memory_order_relaxed);impl_->equalizer.reset(eqGains,fx.eqMaster.load(std::memory_order_relaxed),48000);
    std::fill(impl_->echoBuffer.begin(), impl_->echoBuffer.end(), 0.0f);impl_->echoWrite=0;
    std::fill(impl_->reverbA.begin(), impl_->reverbA.end(), 0.0f);std::fill(impl_->reverbB.begin(), impl_->reverbB.end(), 0.0f);impl_->reverbWriteA=impl_->reverbWriteB=0;std::memset(impl_->reverbDamped,0,sizeof(impl_->reverbDamped));
}

void AudioEngine::render(float* output, unsigned int frameCount) {
    std::fill(output, output + static_cast<size_t>(frameCount) * 2, 0.0f);
    if (!playing_ || paused_ || !doc_ || doc_->samples.empty()) return;

    const bool generalBypass = fx.generalBypass.load(std::memory_order_relaxed);
    const bool eqBypass = fx.eqBypass.load(std::memory_order_relaxed);
    const bool echoBypass = fx.echoBypass.load(std::memory_order_relaxed);
    const bool reverbBypass = fx.reverbBypass.load(std::memory_order_relaxed);
    const float gain = fx.gain.load(std::memory_order_relaxed);
    const bool gainActive = !generalBypass && std::abs(gain - 1.0f) > 0.000001f;
    std::array<float, EQ_BAND_COUNT> eqGains{};for(int band=0;band<EQ_BAND_COUNT;++band)eqGains[band]=fx.eqBandDb[band].load(std::memory_order_relaxed);
    const float eqMaster = std::clamp(fx.eqMaster.load(std::memory_order_relaxed),0.0f,1.0f);
    const bool eqActive = !eqBypass && eqMaster>0.000001f && std::any_of(eqGains.begin(),eqGains.end(),[](float bandGain){return std::abs(bandGain)>0.000001f;});
    const float speed = generalBypass ? 1.0f : std::clamp(fx.speed.load(std::memory_order_relaxed), 0.5f, 2.0f);
    const float pitch = generalBypass ? 0.0f : std::clamp(fx.pitch.load(std::memory_order_relaxed), -12.0f, 12.0f);
    const float resampleRate = generalBypass ? 48000.0f : std::clamp(fx.resampleRateHz.load(std::memory_order_relaxed), 8000.0f, 96000.0f);
    const float playbackRate = generalBypass ? 48000.0f : std::clamp(fx.playbackRateHz.load(std::memory_order_relaxed), 8000.0f, 96000.0f);
    const float echoDelay = std::clamp(fx.echoDelayMs.load(std::memory_order_relaxed), 10.0f, 1000.0f);
    const float echoFeedback = std::clamp(fx.echoFeedback.load(std::memory_order_relaxed), 0.0f, 0.98f);
    const float echoMix = std::clamp(fx.echoMix.load(std::memory_order_relaxed), 0.0f, 1.0f);
    const float reverbRoom = std::clamp(fx.reverbRoom.load(std::memory_order_relaxed), 0.0f, 0.98f);
    const float reverbDamping = std::clamp(fx.reverbDamping.load(std::memory_order_relaxed), 0.0f, 0.98f);
    const float reverbMix = std::clamp(fx.reverbMix.load(std::memory_order_relaxed), 0.0f, 1.0f);
    const bool echoActive = !echoBypass && echoMix > 0.000001f;
    const bool reverbActive = !reverbBypass && reverbMix > 0.000001f;
    const size_t echoDelayFrames = std::clamp<size_t>(static_cast<size_t>(echoDelay * 48.0f), 1, 47999);
    const size_t total = doc_->frames();

    // Only the general panel owns SoundTouch. Other bypasses reset just their
    // own lightweight state so toggling one panel cannot disturb the others.
    if (generalBypass != impl_->appliedGeneralBypass) {
        impl_->timePitch.clear();
        impl_->studio.reset();
        impl_->sourcePosition = std::min(static_cast<size_t>(position_.load(std::memory_order_relaxed)), end_);
        impl_->inputFinished = false;
        impl_->appliedGeneralBypass = generalBypass;
    }
    if (eqBypass != impl_->appliedEqBypass || eqActive != impl_->appliedEqActive) {
        impl_->equalizer.reset(eqGains,eqMaster,48000);
        impl_->appliedEqBypass = eqBypass;
        impl_->appliedEqActive = eqActive;
    }
    impl_->equalizer.prepare(eqGains,eqMaster,48000,frameCount,true);
    if (echoBypass != impl_->appliedEchoBypass || echoActive != impl_->appliedEchoActive) {
        std::fill(impl_->echoBuffer.begin(), impl_->echoBuffer.end(), 0.0f);
        impl_->echoWrite = 0;
        impl_->appliedEchoBypass = echoBypass;
        impl_->appliedEchoActive = echoActive;
    }
    if (reverbBypass != impl_->appliedReverbBypass || reverbActive != impl_->appliedReverbActive) {
        std::fill(impl_->reverbA.begin(), impl_->reverbA.end(), 0.0f);
        std::fill(impl_->reverbB.begin(), impl_->reverbB.end(), 0.0f);
        impl_->reverbWriteA = impl_->reverbWriteB = 0;
        std::memset(impl_->reverbDamped, 0, sizeof(impl_->reverbDamped));
        impl_->appliedReverbBypass = reverbBypass;
        impl_->appliedReverbActive = reverbActive;
    }
    if (speed != impl_->appliedSpeed) {
        impl_->timePitch.setTempo(speed);
        impl_->appliedSpeed = speed;
    }
    if (pitch != impl_->appliedPitch) {
        impl_->timePitch.setPitchSemiTones(pitch);
        impl_->appliedPitch = pitch;
    }
    if (resampleRate != impl_->appliedResampleRate || playbackRate != impl_->appliedPlaybackRate) {
        impl_->timePitch.clear();
        impl_->studio.reset();
        impl_->sourcePosition = std::min(static_cast<size_t>(position_.load(std::memory_order_relaxed)), end_);
        impl_->inputFinished = false;
        impl_->timePitch.setRate(playbackRate / 48000.0f);
        impl_->appliedResampleRate = resampleRate;
        impl_->appliedPlaybackRate = playbackRate;
    }

    unsigned int made = 0;
    while (made < frameCount && total > 0) {
        const unsigned int received = impl_->timePitch.receiveSamples(
            output + static_cast<size_t>(made) * 2, frameCount - made);
        if (received > 0) {
            for (unsigned int frame = 0; frame < received; ++frame) {
                const float eqWet=eqActive?impl_->equalizer.nextMix():0.0f;
                for (int channel = 0; channel < 2; ++channel) {
                    float x = output[(static_cast<size_t>(made) + frame) * 2 + channel];
                    if (eqActive) x=impl_->equalizer.process(x,channel,eqWet);
                    if (gainActive) x *= gain;
                    if (echoActive) {
                        const size_t echoRead = (impl_->echoWrite + 48000 - echoDelayFrames) % 48000;
                        const float echoed = impl_->echoBuffer[echoRead * 2 + channel];
                        impl_->echoBuffer[impl_->echoWrite * 2 + channel] = std::clamp(x + echoed * echoFeedback, -1.0f, 1.0f);
                        x = x * (1.0f - echoMix) + echoed * echoMix;
                    }
                    if (reverbActive) {
                        const float ra = impl_->reverbA[impl_->reverbWriteA * 2 + channel];
                        const float rb = impl_->reverbB[impl_->reverbWriteB * 2 + channel];
                        const float wet = (ra + rb) * 0.5f;
                        impl_->reverbDamped[channel] = wet * (1.0f - reverbDamping) + impl_->reverbDamped[channel] * reverbDamping;
                        impl_->reverbA[impl_->reverbWriteA * 2 + channel] = std::clamp(x + impl_->reverbDamped[channel] * reverbRoom, -1.0f, 1.0f);
                        impl_->reverbB[impl_->reverbWriteB * 2 + channel] = std::clamp(x + ra * reverbRoom * 0.83f, -1.0f, 1.0f);
                        x = x * (1.0f - reverbMix) + wet * reverbMix;
                    }
                    output[(static_cast<size_t>(made) + frame) * 2 + channel] = std::clamp(x, -1.0f, 1.0f);
                }
                if (echoActive) impl_->echoWrite = (impl_->echoWrite + 1) % 48000;
                if (reverbActive) {
                    impl_->reverbWriteA = (impl_->reverbWriteA + 1) % 1493;
                    impl_->reverbWriteB = (impl_->reverbWriteB + 1) % 2111;
                }
            }
            made += received;
            const double advanced = static_cast<double>(received) * speed * (playbackRate / 48000.0f);
            position_.store(std::min(static_cast<double>(end_), position_.load(std::memory_order_relaxed) + advanced), std::memory_order_relaxed);
            continue;
        }

        if (!impl_->inputFinished) {
            const size_t available = impl_->sourcePosition < end_ ? end_ - impl_->sourcePosition : 0;
            fx.studio.read(impl_->studioParams);
            // Bound the amount of spectral work scheduled at once. Preserve the
            // old 4096-frame fast path when no new panel is active.
            const size_t batch = Studio::enabled(impl_->studioParams) ? 1024 : 4096;
            const unsigned int feed = static_cast<unsigned int>(std::min(batch, available));
            if (feed > 0) {
                impl_->studio.read(doc_->samples.data(),total,doc_->channels,
                    impl_->sourcePosition,end_,feed,resampleRate,impl_->studioParams,
                    impl_->inputBuffer.data());
                impl_->timePitch.putSamples(impl_->inputBuffer.data(), feed);
                impl_->sourcePosition += feed;
            }
            if (impl_->sourcePosition >= end_) {
                impl_->timePitch.flush();
                impl_->inputFinished = true;
            }
            continue;
        }
        break;
    }

    impl_->equalizer.finishBlock();

    // The isolated plug-in processes the exact block sent to the audio device.
    // A bounded wait protects the real-time callback if a third-party plug-in stalls.
    const auto pluginChain=std::atomic_load_explicit(&impl_->plugins,std::memory_order_acquire);
    for(const auto& connection:*pluginChain)if(connection->shared&&connection->request&&connection->response&&InterlockedCompareExchange(&connection->shared->state,0,0)==PluginIpc::Editing){
        const LONG frames = static_cast<LONG>(std::min<unsigned int>(frameCount, PluginIpc::kCapacityFrames));
        const size_t samples = static_cast<size_t>(frames) * PluginIpc::kChannels;
        std::memcpy(connection->shared->input,output,samples*sizeof(float));
        InterlockedExchange(&connection->shared->frameCount,frames);InterlockedExchange(&connection->shared->channels,static_cast<LONG>(PluginIpc::kChannels));
        const LONG sequence=InterlockedIncrement(&connection->shared->requestSequence);ResetEvent(connection->response);SetEvent(connection->request);
        if(WaitForSingleObject(connection->response,12)==WAIT_OBJECT_0&&InterlockedCompareExchange(&connection->shared->responseSequence,0,0)==sequence){
            std::memcpy(output,connection->shared->output,samples*sizeof(float));
        }
    }

    if (impl_->inputFinished && impl_->timePitch.numSamples() == 0) {
        position_.store(static_cast<double>(end_), std::memory_order_relaxed);
        playing_ = false;
        if (!impl_->completionPosted.exchange(true) && notify_)
            PostMessageW(notify_, WM_APP + 2, 0, 0);
    }
}
