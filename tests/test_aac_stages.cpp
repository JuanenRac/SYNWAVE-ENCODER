// =============================================================================
// SYNWAVE - tests/test_aac_stages.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/aac_stages.hpp"

#include <cmath>
#include <vector>

#include "check.hpp"

using namespace synwave::encoder;

namespace {

// Reads the access unit back following the same syntax: true when it is a silent element, fill elements and the end, and
// fills the bytes exactly.
bool silent(const std::vector<std::uint8_t>& au, bool stereo) {
    std::size_t at = 0;
    const auto get = [&](unsigned bits) {
        unsigned out = 0;
        while (bits-- > 0) {
            const unsigned bit = at / 8 < au.size() ? (au[at / 8] >> (7 - at % 8)) & 1U : 0U;
            out = (out << 1) | bit;
            ++at;
        }
        return out;
    };
    if (get(3) != (stereo ? aac::kIdCpe : aac::kIdSce) || get(4) != 0 || (stereo && get(1) != 0)) {
        return false;
    }
    for (int channel = 0; channel < (stereo ? 2 : 1); ++channel) {
        if (get(8) != 0 || get(14) != 0) {
            return false;
        }
    }
    for (;;) {
        const unsigned id = get(3);
        if (id == aac::kIdEnd) {
            break;
        }
        if (id != aac::kIdFil) {
            return false;
        }
        std::size_t count = get(4);
        if (count == 15) {
            count += get(8);
            --count;  // count 15 and the extra byte, less one
        }
        for (std::size_t i = 0; i < count; ++i) {
            const unsigned byte = get(8);
            if (byte != (i == 0 ? aac::kExtFillData << 4 : aac::kFillByte)) {
                return false;
            }
        }
    }
    return (at + 7) / 8 == au.size();
}

}  // namespace

int main() {
    CHECK(aac::silent_access_unit(false, 3).empty() && aac::silent_access_unit(true, 6).empty());
    CHECK(aac::silent_access_unit(true, 2049).empty());
    for (std::size_t size = 4; size <= 1200; ++size) {
        const std::vector<std::uint8_t> mono = aac::silent_access_unit(false, size);
        CHECK(mono.size() == size && silent(mono, false));
        if (size >= 7) {
            const std::vector<std::uint8_t> stereo = aac::silent_access_unit(true, size);
            CHECK(stereo.size() == size && silent(stereo, true));
        }
    }

    // Time domain aliasing cancels: the middle frames of three transforms give the signal back.
    std::vector<double> signal(4 * aac::kFrameSamples);
    for (std::size_t n = 0; n < signal.size(); ++n) {
        signal[n] = std::sin(0.01 * static_cast<double>(n)) + 0.3 * std::sin(0.37 * static_cast<double>(n));
    }
    std::vector<double> output(signal.size(), 0.0);
    for (std::size_t frame = 0; frame < 3; ++frame) {
        const auto from = signal.begin() + static_cast<std::ptrdiff_t>(frame * aac::kFrameSamples);
        const std::vector<double> block(from, from + static_cast<std::ptrdiff_t>(2 * aac::kFrameSamples));
        const std::vector<double> back = aac::imdct(aac::mdct(block));
        CHECK(back.size() == 2 * aac::kFrameSamples);
        for (std::size_t n = 0; n < back.size(); ++n) {
            output[frame * aac::kFrameSamples + n] += back[n];
        }
    }
    for (std::size_t n = aac::kFrameSamples; n < 3 * aac::kFrameSamples; ++n) {
        CHECK(std::abs(output[n] - signal[n]) < 1e-9);
    }
    CHECK(aac::mdct(std::vector<double>(10)).empty() && aac::imdct(std::vector<double>(10)).empty());

    // The quantiser: zero stays zero, the sign is kept, the limit holds and the error is small for large values.
    CHECK(aac::quantise(0.0, 100) == 0 && aac::quantise(-16.0, 100) == -8 && aac::quantise(16.0, 100) == 8);
    CHECK(aac::quantise(1e9, 100) == aac::kMaxQuantised && aac::quantise(-1e9, 100) == -aac::kMaxQuantised);
    for (const double value : {1000.0, -1234.5, 20000.0}) {
        for (const int scale : {90, 100, 112}) {
            const double back = aac::dequantise(aac::quantise(value, scale), scale);
            CHECK(std::abs(back - value) / std::abs(value) < 0.1);
        }
    }
    return 0;
}
