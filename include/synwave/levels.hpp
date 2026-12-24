// =============================================================================
// SYNWAVE - include/synwave/levels.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace synwave::encoder {

// The levels of a stereo signal for a VU meter, with a clipping flag and silence detection. Fed with one block of 24 ms after
// another. Peak and RMS are those of the last 312 ms, so a reader at any rate gets a steady value; the held peak keeps the
// highest sample for 2 s. A channel is flagged as clipping for 2 s after a sample at full scale. Silence is every sample of
// both channels under the threshold for `after_s` seconds (0 switches the detection off).
class LevelMeter {
public:
    static constexpr std::size_t kWindowBlocks = 13;  // 312 ms
    static constexpr unsigned kHoldBlocks = 84;       // 2.016 s
    static constexpr double kFloorDb = -120.0;

    // `gain_db` is the gain already applied to the audio: with a negative one, full scale at the input arrives lower.
    void configure(int threshold_db, unsigned after_s, int gain_db = 0) {
        threshold_ = std::pow(10.0, threshold_db / 20.0);
        after_blocks_ = static_cast<unsigned long long>(after_s) * 1000ULL / 24ULL;
        clip_at_ = 0.999 * std::min(1.0, std::pow(10.0, gain_db / 20.0));
    }

    void push(const std::vector<float>& stereo) {
        Block block;
        bool quiet = true;
        bool full_scale[2] = {};
        for (std::size_t i = 0; i + 1 < stereo.size(); i += 2) {
            for (std::size_t c = 0; c < 2; ++c) {
                const double v = std::fabs(static_cast<double>(stereo[i + c]));
                block.peak[c] = std::max(block.peak[c], v);
                block.sum[c] += v * v;
                quiet = quiet && v < threshold_;
                if (v >= clip_at_) {
                    full_scale[c] = true;
                    ++clip_samples_;
                }
            }
            ++block.count;
        }
        window_[next_] = block;
        next_ = (next_ + 1) % kWindowBlocks;
        for (std::size_t c = 0; c < 2; ++c) {
            if (block.peak[c] >= held_[c] || ++held_age_[c] >= kHoldBlocks) {
                held_[c] = block.peak[c] >= held_[c] ? block.peak[c] : window_peak(c);
                held_age_[c] = 0;
            }
            clip_left_[c] = full_scale[c] ? kHoldBlocks : clip_left_[c] > 0 ? clip_left_[c] - 1 : 0;
        }
        quiet_blocks_ = quiet ? quiet_blocks_ + 1 : 0;
    }

    double peak_db(std::size_t channel) const { return decibels(window_peak(channel)); }
    double rms_db(std::size_t channel) const {
        double sum = 0.0;
        std::size_t count = 0;
        for (const Block& block : window_) {
            sum += block.sum[channel];
            count += block.count;
        }
        return decibels(count == 0 ? 0.0 : std::sqrt(sum / static_cast<double>(count)));
    }
    double hold_db(std::size_t channel) const { return decibels(held_[channel]); }
    bool clipping(std::size_t channel) const { return clip_left_[channel] > 0; }
    unsigned long long clip_samples() const { return clip_samples_; }
    bool silent() const { return after_blocks_ != 0 && quiet_blocks_ >= after_blocks_; }
    unsigned long long silent_seconds() const { return quiet_blocks_ * 24ULL / 1000ULL; }

    // The object of the status and levels files.
    std::string json() const {
        const auto pair = [](double left, double right) {
            char text[48];
            std::snprintf(text, sizeof(text), "[%.1f,%.1f]", left, right);
            return std::string(text);
        };
        return "{\"peak_dbfs\":" + pair(peak_db(0), peak_db(1)) + ",\"rms_dbfs\":" + pair(rms_db(0), rms_db(1)) +
               ",\"hold_dbfs\":" + pair(hold_db(0), hold_db(1)) + ",\"clip\":[" + (clipping(0) ? "true" : "false") + "," +
               (clipping(1) ? "true" : "false") + "],\"clip_samples\":" + std::to_string(clip_samples_) +
               ",\"silent\":" + (silent() ? "true" : "false") + ",\"silent_s\":" + std::to_string(silent_seconds()) + "}";
    }

    // One line for a terminal: a bar of RMS from -60 to 0 dBFS per channel, the held peak marked in it.
    std::string bar(const std::string& name) const {
        static constexpr int kCells = 30;
        const auto cell = [](double db) { return std::clamp(static_cast<int>((db + 60.0) / 2.0), 0, kCells); };
        std::string line = name;
        for (std::size_t c = 0; c < 2; ++c) {
            std::string cells(kCells, '.');
            std::fill(cells.begin(), cells.begin() + cell(rms_db(c)), '#');
            const int held = cell(hold_db(c));
            if (held > 0) {
                cells[static_cast<std::size_t>(held - 1)] = '|';
            }
            char value[16];
            std::snprintf(value, sizeof(value), "%6.1f", hold_db(c));
            line += std::string(c == 0 ? " L [" : "  R [") + cells + "] " + value + (clipping(c) ? " CLIP" : "     ");
        }
        return line + (silent() ? "  SILENT" : "");
    }

private:
    struct Block {
        double peak[2] = {};
        double sum[2] = {};
        std::size_t count = 0;
    };

    static double decibels(double value) { return value > 1e-6 ? 20.0 * std::log10(value) : kFloorDb; }
    double window_peak(std::size_t channel) const {
        double peak = 0.0;
        for (const Block& block : window_) {
            peak = std::max(peak, block.peak[channel]);
        }
        return peak;
    }

    double threshold_ = 0.001;
    double clip_at_ = 0.999;
    unsigned long long after_blocks_ = 1250;
    unsigned long long quiet_blocks_ = 0;
    unsigned long long clip_samples_ = 0;
    Block window_[kWindowBlocks];
    std::size_t next_ = 0;
    double held_[2] = {};
    unsigned held_age_[2] = {};
    unsigned clip_left_[2] = {};
};

}  // namespace synwave::encoder
