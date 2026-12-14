#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <memory>

// Internal timeline: stereo, 48 kHz. Indices are also the portable preset order.
namespace Studio {
enum Boost { OH_FIDELITY, OH_AMBIENCE, OH_SURROUND, OH_DYNAMIC, OH_HYPERBASS,
    OH_EPICENTER, OH_SOUND8D, OH_BASS, OH_SUB, OH_TWEETER, OH_SUPER, OH_BOOST_COUNT };
enum Clean { OH_VOICE_NOISE, OH_MUSIC_NOISE, OH_CLICK, OH_THUMP, OH_POP, OH_BREATH,
    OH_BLEED, OH_DECLIP, OH_CRACKLE, OH_CLIP, OH_DEESS, OH_HUM, OH_PLOSIVE,
    OH_REVERB, OH_CLOTH, OH_WIND, OH_MOUTH, OH_CLEAN_COUNT };
constexpr int OH_CLEAN_PARAM(int i) { return OH_BOOST_COUNT+3*i; }
constexpr int OH_ISOLATE=OH_CLEAN_PARAM(OH_CLEAN_COUNT);
constexpr int OH_ISO_MIX=OH_ISOLATE+1, OH_ISO_FOCUS=OH_ISOLATE+2, OH_COUNT=OH_ISOLATE+3;
constexpr int boostPanel=5, cleanPanel=6, isolatePanel=7;
constexpr bool panel(int n) { return n>=boostPanel && n<=isolatePanel; }
constexpr int beginIndex(int n) {
    return n==boostPanel?0:n==cleanPanel?int(OH_BOOST_COUNT):n==isolatePanel?OH_ISOLATE:OH_COUNT;
}
constexpr int count(int n) { return beginIndex(n+1)-beginIndex(n); }
struct Control {
    const wchar_t* label;
    double low,high,initial,step;
    const wchar_t* unit;
    double clamp(double x) const {
        if (!std::isfinite(x)) return initial;
        x=std::clamp(x,low,high);
        return std::clamp(std::round(x/step)*step,low,high);
    }
};
inline constexpr const wchar_t* tools[] = {
    L"Ruido de voz",
    L"Ruido de música",
    L"Clics",
    L"Golpes",
    L"Pop",
    L"Aliento",
    L"Sangrado",
    L"Recorte",
    L"Crujidos",
    L"Clip",
    L"Sibilancia (ess)",
    L"Zumbido eléctrico",
    L"Plosive",
    L"Reverberación (eco)",
    L"Crujido de ropa",
    L"Viento",
    L"Chasquidos bucales",
};
inline constexpr Control controls[] = {
    {L"Fidelidad", 0, 100, 0, 1, L"%"},
    {L"Ambiente", 0, 100, 0, 1, L"%"},
    {L"3D Surround", 0, 100, 0, 1, L"%"},
    {L"Dynamic boost", 0, 100, 0, 1, L"%"},
    {L"Hyperbass", 0, 100, 0, 1, L"%"},
    {L"Epicenter Bass", 0, 100, 0, 1, L"%"},
    {L"8D Sound", 0, 100, 0, 1, L"%"},
    {L"Bass Booster", 0, 100, 0, 1, L"%"},
    {L"Subwoofer", 0, 100, 0, 1, L"%"},
    {L"Tweeter", 0, 100, 0, 1, L"%"},
    {L"Super Tweeter", 0, 100, 0, 1, L"%"},
    // Ruido de voz
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Umbral", -75, -22, -43, 1, L"dB"},
    {L"Protección de voz", 0, 100, 58, 1, L"%"},
    // Ruido de música
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Umbral", -85, -25, -54, 1, L"dB"},
    {L"Conservar detalle", 0, 100, 75, 1, L"%"},
    // Clics
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Sensibilidad", 0, 100, 62, 1, L"%"},
    {L"Ancho máximo", 1, 12, 5, 1, L"muestras"},
    // Golpes
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Frecuencia límite", 60, 410, 180, 10, L"Hz"},
    {L"Liberación", 25, 350, 140, 5, L"ms"},
    // Pop
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Frecuencia límite", 60, 300, 150, 10, L"Hz"},
    {L"Sensibilidad", 0, 100, 62, 1, L"%"},
    // Aliento
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Umbral", -60, -8, -28, 1, L"dB"},
    {L"Inicio de banda", 1200, 6800, 2800, 10, L"Hz"},
    // Sangrado
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Umbral", -80, -8, -42, 1, L"dB"},
    {L"Liberación", 20, 700, 180, 5, L"ms"},
    // Recorte
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Umbral", -14, 0, -0.4, 0.1, L"dB"},
    {L"Duración máxima", 0.1, 2, 1.4, 0.1, L"ms"},
    // Crujidos
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Sensibilidad", 0, 100, 62, 1, L"%"},
    {L"Nivel mínimo", -85, -20, -55, 1, L"dB"},
    // Clip
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Techo de salida", -24, 0, -1, 0.5, L"dB"},
    {L"Suavidad", 0, 100, 35, 1, L"%"},
    // Sibilancia (ess)
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Frecuencia central", 2200, 11000, 6400, 10, L"Hz"},
    {L"Umbral relativo", -38, -3, -15, 1, L"dB"},
    // Zumbido eléctrico
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Frecuencia de red", 50, 60, 60, 10, L"Hz"},
    {L"Bandas", 1, 8, 4, 1, L""},
    // Plosive
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Frecuencia límite", 60, 340, 190, 10, L"Hz"},
    {L"Sensibilidad", 0, 100, 62, 1, L"%"},
    // Reverberación (eco)
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Duración de cola", 80, 1600, 480, 10, L"ms"},
    {L"Protección", 0, 100, 65, 1, L"%"},
    // Crujido de ropa
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Inicio de banda", 450, 4000, 1350, 10, L"Hz"},
    {L"Sensibilidad", 0, 100, 62, 1, L"%"},
    // Viento
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Frecuencia límite", 60, 350, 160, 10, L"Hz"},
    {L"Sensibilidad", 0, 100, 62, 1, L"%"},
    // Chasquidos bucales
    {L"Intensidad", 0, 100, 0, 1, L"%"},
    {L"Sensibilidad", 0, 100, 62, 1, L"%"},
    {L"Duración", 1, 24, 5, 1, L"ms"},
    {L"Modo", 0, 2, 0, 1, L""},
    {L"Intensidad", 0, 100, 100, 1, L"%"},
    {L"Enfoque central", 0, 100, 50, 1, L"%"},
};
static_assert(sizeof(controls)/sizeof(Control)==OH_COUNT && sizeof(tools)/sizeof(*tools)==OH_CLEAN_COUNT);
using Params=std::array<double,OH_COUNT>;
constexpr Params defaults() {
    Params p{};
    for(int i=0;i<OH_COUNT;++i) p[i]=controls[i].initial;
    return p;
}
inline void reset(Params& p,int n) {
    for(int i=beginIndex(n);i<beginIndex(n+1);++i) p[i]=controls[i].initial;
}
inline bool changed(const Params& p,int n) {
    for(int i=beginIndex(n);i<beginIndex(n+1);++i)
        if(std::abs(p[i]-controls[i].initial)>1e-6) return true;
    return false;
}
inline bool enabled(const Params& p,int n) {
    if(n==isolatePanel) return p[OH_ISOLATE]>0 && p[OH_ISO_MIX]>0;
    for(int i=beginIndex(n);i<beginIndex(n+1);i+=(n==cleanPanel?3:1))
        if(p[i]>0) return true;
    return false;
}
inline bool enabled(const Params& p) {
    return enabled(p,boostPanel)||enabled(p,cleanPanel)||enabled(p,isolatePanel);
}

// Single UI writer. The audio callback never waits for a preset or reset.
// On contention it keeps the preceding complete snapshot for one more block.
class Settings {
    static_assert(std::atomic<double>::is_always_lock_free);
    std::array<std::atomic<double>,OH_COUNT> slots{};
    std::atomic<unsigned> revision{0};
public:
    std::array<std::atomic<bool>,3> bypass{};
    Settings() { publish(defaults()); }
    void publish(const Params& p) {
        revision.fetch_add(1);
        for(int i=0;i<OH_COUNT;++i) slots[i].store(p[i]);
        revision.fetch_add(1);
    }
    Params effective(Params p) const {
        for(int n=boostPanel;n<=isolatePanel;++n)
            if(bypass[n-boostPanel].load(std::memory_order_relaxed)||!enabled(p,n)) reset(p,n);
        return p;
    }
    bool read(Params& target) const {
        const unsigned before=revision.load();
        if(before&1u) return false;
        Params p;
        for(int i=0;i<OH_COUNT;++i) p[i]=slots[i].load();
        if(before!=revision.load()) return false;
        target=effective(p);
        return true;
    }
};

// Preallocated per stream. read() writes interleaved stereo at the requested
// timeline position. Lookahead is zero padded at the selection boundary.
class Stream {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Stream();
    ~Stream();
    void reset();
    void read(const float* samples, std::size_t total, int channels, std::size_t first,
              std::size_t end, unsigned frames, float resampleRate, const Params& p, float* out);
};
}
