// =============================================================================
// SYNWAVE - include/synwave/rate32.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace synwave::encoder {

// Interleaved stereo from 48 to 32 kHz, for DAB+ at 32 kHz: two samples for every three, through one low-pass at the rate of
// 96 kHz between them (Blackman windowed sinc, -6 dB at 15.2 kHz).
class To32k {
public:
    static constexpr std::size_t kTaps = 191;

    To32k() {
        constexpr double pi = 3.14159265358979323846;
        const double edge = 15200.0 / 96000.0;
        double sum = 0.0;
        for (std::size_t n = 0; n < kTaps; ++n) {
            const double t = static_cast<double>(n) - (kTaps - 1) / 2.0;
            const double sinc = t == 0.0 ? 2.0 * edge : std::sin(2.0 * pi * edge * t) / (pi * t);
            const double x = 2.0 * static_cast<double>(n) / (kTaps - 1) - 1.0;
            h_[n] = sinc * (0.42 + 0.5 * std::cos(pi * x) + 0.08 * std::cos(2.0 * pi * x));
            sum += h_[n];
        }
        for (double& v : h_) {
            v *= 2.0 / sum;  // every second sample of the 96 kHz signal is zero
        }
    }

    void reset() {
        line_.clear();
        next_ = 0;
    }

    std::vector<float> process(const std::vector<float>& stereo) {
        if (line_.empty()) {
            line_.assign(2 * (kTaps / 2 + 1), 0.0F);
        }
        line_.insert(line_.end(), stereo.begin(), stereo.end());
        const std::size_t frames = line_.size() / 2;
        std::vector<float> out;
        // `next_` is the time of the next output in the 96 kHz signal, counted from the first frame held.
        for (; (next_ + kTaps - 1) / 2 < frames; next_ += 3) {
            for (std::size_t c = 0; c < 2; ++c) {
                double sum = 0.0;
                for (std::size_t k = next_ % 2; k < kTaps; k += 2) {
                    sum += h_[k] * line_[2 * ((next_ + k) / 2) + c];
                }
                out.push_back(static_cast<float>(std::clamp(sum, -1.0, 1.0)));
            }
        }
        const std::size_t used = next_ / 2;
        line_.erase(line_.begin(), line_.begin() + static_cast<std::ptrdiff_t>(2 * used));
        next_ -= 2 * used;
        return out;
    }

private:
    std::array<double, kTaps> h_{};
    std::vector<float> line_;
    std::size_t next_ = 0;
};

}  // namespace synwave::encoder
