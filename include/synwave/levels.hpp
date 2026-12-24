// =============================================================================
// SYNWAVE - include/synwave/levels.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace synwave::encoder {

// The level of a stereo signal and whether it has gone silent. Fed with one block of 24 ms after another; the peak and RMS
// values are those of the last whole second. Silence is every sample of both channels under the threshold for `after_s`
// seconds (0 switches the detection off).
class LevelMeter {
public:
    static constexpr unsigned kBlocksPerSecond = 42;  // 1.008 s
    static constexpr double kFloorDb = -120.0;

    void configure(int threshold_db, unsigned after_s) {
        threshold_ = std::pow(10.0, threshold_db / 20.0);
        after_blocks_ = static_cast<unsigned long long>(after_s) * 1000ULL / 24ULL;
    }

    void push(const std::vector<float>& stereo) {
        bool quiet = true;
        for (std::size_t i = 0; i + 1 < stereo.size(); i += 2) {
            for (std::size_t c = 0; c < 2; ++c) {
                const double v = std::fabs(static_cast<double>(stereo[i + c]));
                peak_now_[c] = std::max(peak_now_[c], v);
                sum_[c] += v * v;
                quiet = quiet && v < threshold_;
            }
            ++count_;
        }
        quiet_blocks_ = quiet ? quiet_blocks_ + 1 : 0;
        if (++blocks_ == kBlocksPerSecond) {
            for (std::size_t c = 0; c < 2; ++c) {
                peak_db_[c] = decibels(peak_now_[c]);
                rms_db_[c] = decibels(count_ == 0 ? 0.0 : std::sqrt(sum_[c] / static_cast<double>(count_)));
                peak_now_[c] = 0.0;
                sum_[c] = 0.0;
            }
            blocks_ = 0;
            count_ = 0;
        }
    }

    double peak_db(std::size_t channel) const { return peak_db_[channel]; }
    double rms_db(std::size_t channel) const { return rms_db_[channel]; }
    bool silent() const { return after_blocks_ != 0 && quiet_blocks_ >= after_blocks_; }
    unsigned long long silent_seconds() const { return quiet_blocks_ * 24ULL / 1000ULL; }

private:
    static double decibels(double value) { return value > 1e-6 ? 20.0 * std::log10(value) : kFloorDb; }

    double threshold_ = 0.001;
    unsigned long long after_blocks_ = 1250;
    unsigned long long quiet_blocks_ = 0;
    double peak_now_[2] = {};
    double sum_[2] = {};
    double peak_db_[2] = {kFloorDb, kFloorDb};
    double rms_db_[2] = {kFloorDb, kFloorDb};
    std::size_t count_ = 0;
    unsigned blocks_ = 0;
};

}  // namespace synwave::encoder
