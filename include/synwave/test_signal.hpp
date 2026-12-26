// =============================================================================
// SYNWAVE - include/synwave/test_signal.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "synwave/text_config.hpp"

// Test signals made by the encoder itself, for lining up a chain: what "test:..." names in an audio input. They are not
// programme audio. The level is -18 dBFS peak (the alignment level of EBU R68); _gain_db moves it.
//
//   test:tone or test:tone:HZ   a sine, 1000 Hz unless said, the same on both sides
//   test:sweep                  20 Hz to 20 kHz in ten seconds, logarithmic, over and over
//   test:noise                  white noise, the same on both sides
//   test:channels               one second of 1 kHz on the left alone, then one of 440 Hz on the right alone
namespace synwave::encoder::input {

constexpr double kTestPeak = 0.12589254117941673;  // -18 dBFS

class TestSignal {
public:
    enum class Shape { Tone, Sweep, Noise, Channels };

    // False, leaving the signal as it was, for a name that is none of the above.
    bool parse(std::string_view name) {
        if (name == "sweep") {
            shape_ = Shape::Sweep;
        } else if (name == "noise") {
            shape_ = Shape::Noise;
        } else if (name == "channels") {
            shape_ = Shape::Channels;
        } else if (name == "tone") {
            shape_ = Shape::Tone;
            hz_ = 1000.0;
        } else if (name.rfind("tone:", 0) == 0) {
            unsigned long hz = 0;
            if (!text::to_unsigned(name.substr(5), 10, 20000UL, hz) || hz < 20) {
                return false;
            }
            shape_ = Shape::Tone;
            hz_ = static_cast<double>(hz);
        } else {
            return false;
        }
        return true;
    }

    // The next `frames` sample frames, interleaved stereo at 48 kHz.
    void read(std::size_t frames, std::vector<float>& stereo) {
        constexpr double kRate = 48000.0;
        constexpr double kTurn = 6.283185307179586;
        stereo.assign(frames * 2, 0.0F);
        for (std::size_t i = 0; i < frames; ++i, ++at_) {
            double left = 0.0;
            double right = 0.0;
            if (shape_ == Shape::Noise) {
                seed_ ^= seed_ << 13;
                seed_ ^= seed_ >> 7;
                seed_ ^= seed_ << 17;
                left = right = static_cast<double>(seed_ >> 11) * (2.0 / 9007199254740992.0) - 1.0;
            } else {
                double hz = hz_;
                const bool second = shape_ == Shape::Channels && (at_ / 48000U) % 2U == 1U;
                if (shape_ == Shape::Sweep) {
                    hz = 20.0 * std::pow(1000.0, static_cast<double>(at_ % 480000U) / 480000.0);
                } else if (shape_ == Shape::Channels) {
                    hz = second ? 440.0 : 1000.0;
                }
                phase_ = std::fmod(phase_ + kTurn * hz / kRate, kTurn);
                left = right = std::sin(phase_);
                if (shape_ == Shape::Channels) {
                    (second ? left : right) = 0.0;
                }
            }
            stereo[2 * i] = static_cast<float>(left * kTestPeak);
            stereo[2 * i + 1] = static_cast<float>(right * kTestPeak);
        }
    }

private:
    Shape shape_ = Shape::Tone;
    double hz_ = 1000.0;
    double phase_ = 0.0;
    std::uint64_t at_ = 0;
    std::uint64_t seed_ = 0x9E3779B97F4A7C15ULL;
};

}  // namespace synwave::encoder::input
