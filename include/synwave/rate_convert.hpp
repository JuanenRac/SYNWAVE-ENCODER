// =============================================================================
// SYNWAVE - include/synwave/rate_convert.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

#include "synwave/async_resampler.hpp"

namespace synwave::encoder {

constexpr unsigned kLowestInputRate = 8000;
constexpr unsigned kHighestInputRate = 192000;

inline bool convertible_rate(unsigned rate_hz) { return rate_hz >= kLowestInputRate && rate_hz <= kHighestInputRate; }

// A whole piece of interleaved audio from `from_hz` to `to_hz`, without delay, as long in time as it came. The low-pass lies at
// 0.92 of the lower of the two Nyquist frequencies. Empty for a rate that cannot be converted or no channel.
inline std::vector<float> convert_rate(const std::vector<float>& interleaved, std::size_t channels, unsigned from_hz,
                                       unsigned to_hz = 48000) {
    if (channels == 0 || !convertible_rate(from_hz) || !convertible_rate(to_hz)) {
        return {};
    }
    const std::size_t frames = interleaved.size() / channels;
    if (from_hz == to_hz) {
        return {interleaved.begin(), interleaved.begin() + static_cast<std::ptrdiff_t>(frames * channels)};
    }
    constexpr std::size_t kBlock = 4096;
    const double nyquist = 0.5 * std::min(from_hz, to_hz);
    input::AsyncResampler resampler(channels, from_hz, to_hz, kBlock + input::AsyncResampler::kTaps, 0.92 * nyquist);
    const auto wanted = static_cast<std::size_t>((static_cast<unsigned long long>(frames) * to_hz + from_hz / 2) / from_hz);
    std::vector<float> out(wanted * channels, 0.0F);
    std::size_t done = 0;
    const std::vector<float> silence(input::AsyncResampler::kTaps * channels, 0.0F);  // lets the last samples out
    for (std::size_t at = 0; done < wanted;) {
        const std::size_t take = std::min(kBlock, frames - at);
        if (take > 0) {
            at += resampler.push(interleaved.data() + at * channels, take);
        } else {
            resampler.push(silence.data(), input::AsyncResampler::kTaps);
        }
        for (std::size_t got = 1; got > 0 && done < wanted; done += got) {
            got = resampler.read(out.data() + done * channels, std::min(kBlock, wanted - done));
        }
    }
    return out;
}

}  // namespace synwave::encoder
