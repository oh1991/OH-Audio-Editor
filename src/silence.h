#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include <stdexcept>

namespace pauses {
// The editor and its FFmpeg import path use interleaved stereo at 48 kHz.
struct Gap { size_t start, length; };
enum class Mode { Remove, Resize, Tone, File };
struct Settings {
    int filter = 0; // all, shorter, longer
    int limit = 500, minimum = 50, db = -45;
    Mode mode = Mode::Remove;
    int duration = 250, hz = 1000, volume = 20;
};

inline std::vector<Gap> detect(const std::vector<float>& data, size_t first, size_t end,
                               const Settings& s) {
    std::vector<Gap> gaps;
    const float threshold = std::pow(10.f, s.db / 20.f);
    size_t start = first;
    auto finish = [&](size_t at) {
        size_t n = at - start;
        if (n >= 48u*s.minimum && (!s.filter ||
            (s.filter == 1 ? n < 48u*s.limit : n > 48u*s.limit)))
            gaps.push_back({start,n});
    };
    for (size_t i = first; i < end; ++i) {
        if (std::abs(data[i*2]) <= threshold && std::abs(data[i*2+1]) <= threshold) continue;
        if (i > start) finish(i);
        start = i+1;
    }
    finish(end);
    return gaps;
}

inline std::vector<float> render(const std::vector<float>& data, const std::vector<Gap>& gaps,
                                 const Settings& s, const std::vector<float>& clip) {
    std::vector<float> out;
    size_t frames = data.size()/2;
    auto length = [&](Gap gap) -> size_t {
        if (s.mode == Mode::Remove) return 0;
        if (s.mode == Mode::Resize) return 48u*s.duration;
        return gap.length;
    };
    for (auto gap : gaps) {
        frames -= gap.length;
        if (length(gap) > out.max_size()/2 - frames) throw std::length_error("audio");
        frames += length(gap);
    }
    if (s.mode == Mode::File && (clip.empty() || clip.size()%2)) throw std::invalid_argument("clip");
    out.reserve(2*frames);
    size_t pos = 0;
    for (auto gap : gaps) {
        out.insert(out.end(),data.begin()+pos,data.begin()+2*gap.start);
        pos = 2*(gap.start+gap.length);
        const size_t n = length(gap);
        if (s.mode == Mode::Resize) out.insert(out.end(),2*n,0.f);
        if (s.mode == Mode::File) {
            for (size_t left = n*2; left;) {
                size_t take = std::min(left,clip.size());
                out.insert(out.end(),clip.begin(),clip.begin()+take);
                left -= take;
            }
        }
        if (s.mode == Mode::Tone) {
            for (size_t i=0; i<n; ++i) {
                double ramp = std::min<size_t>({i,n-1-i,144})/144.;
                float value = float(ramp*s.volume*.01*std::sin(6.283185307179586*s.hz*i/48000.));
                out.push_back(value);
                out.push_back(value);
            }
        }
    }
    out.insert(out.end(),data.begin()+pos,data.end());
    return out;
}
}
