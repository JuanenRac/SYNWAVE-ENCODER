// =============================================================================
// SYNWAVE - tests/test_aac_stages.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/aac_stages.hpp"
#include "synwave/dabplus_superframe.hpp"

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

// Direct evaluation of the definition, to compare the fast transform against.
std::vector<double> direct_mdct(const std::vector<double>& x) {
    const std::size_t m = x.size() / 2;
    std::vector<double> out(m, 0.0);
    for (std::size_t k = 0; k < m; ++k) {
        for (std::size_t n = 0; n < x.size(); ++n) {
            out[k] += 2.0 * x[n] *
                      std::cos(aac::kPi / static_cast<double>(m) * (static_cast<double>(n) + 0.5 + static_cast<double>(m) / 2.0) *
                               (static_cast<double>(k) + 0.5));
        }
    }
    return out;
}

// A repeatable noise between -0.5 and +0.5.
double noise(std::uint32_t& state) {
    state = state * 1664525U + 1013904223U;
    return static_cast<double>(state >> 8) / 16777216.0 - 0.5;
}

int filter_bank() {
    std::uint32_t seed = 1;
    for (const std::size_t m : {aac::kShortSamples, aac::kFrameSamples}) {
        std::vector<double> x(2 * m);
        for (double& v : x) {
            v = noise(seed);
        }
        std::vector<double> fast(m);
        aac::detail::Mdct(m).forward(x.data(), fast.data());
        const std::vector<double> slow = direct_mdct(x);
        for (std::size_t k = 0; k < m; ++k) {
            CHECK(std::abs(fast[k] - slow[k]) < 1e-9);
        }
    }

    // Both window shapes add up in power to one over an overlap.
    for (const aac::WindowShape shape : {aac::WindowShape::Sine, aac::WindowShape::KaiserBessel}) {
        for (const std::size_t size : {aac::kShortSamples, aac::kFrameSamples}) {
            const std::vector<double> w = aac::detail::rising_half(shape, size);
            for (std::size_t n = 0; n < size; ++n) {
                CHECK(std::abs(w[n] * w[n] + w[size - 1 - n] * w[size - 1 - n] - 1.0) < 1e-12);
            }
        }
    }

    // Every transition the standard allows, with both shapes, gives the signal back one block later.
    using S = aac::WindowSequence;
    using W = aac::WindowShape;
    const S sequences[] = {S::OnlyLong,   S::LongStart, S::EightShort, S::EightShort, S::LongStop, S::OnlyLong,
                           S::LongStart,  S::EightShort, S::LongStop,  S::LongStart, S::EightShort, S::LongStop, S::OnlyLong};
    aac::Analysis analysis;
    aac::Synthesis synthesis;
    std::vector<double> before(aac::kFrameSamples, 0.0);
    unsigned index = 0;
    for (const S sequence : sequences) {
        const W shape = (index++ / 3) % 2 == 0 ? W::Sine : W::KaiserBessel;
        std::vector<double> segment(aac::kFrameSamples);
        for (double& v : segment) {
            v = noise(seed);
        }
        const std::vector<double> coefficients = analysis.process(segment, sequence, shape);
        CHECK(coefficients.size() == aac::kFrameSamples);
        const std::vector<double> back = synthesis.process(coefficients, sequence, shape);
        for (std::size_t n = 0; n < aac::kFrameSamples; ++n) {
            CHECK(std::abs(back[n] - before[n]) < 1e-9);
        }
        before = segment;
    }
    CHECK(analysis.process(std::vector<double>(10), S::OnlyLong, W::Sine).empty());
    CHECK(synthesis.process(std::vector<double>(10), S::OnlyLong, W::Sine).empty());

    // A click in silence: a start block, short blocks that contain it, a stop block; wherever it falls in the segment.
    for (std::size_t click = 0; click < aac::kFrameSamples; click += 60) {
        aac::BlockSwitcher switcher;
        std::vector<S> seen;
        for (unsigned i = 0; i < 8; ++i) {
            std::vector<double> segment(aac::kFrameSamples, 0.0);
            if (i == 3) {
                segment[click] = 0.9;
            }
            seen.push_back(switcher.push(segment));  // the block that ends with segment i - 1
        }
        // The click is at sample `click` of segment 3. Block b covers segments b - 1 and b and is returned by push b + 1.
        const std::size_t block = click / 120 * 120 >= aac::kFrameSamples / 2 ? 4 : 3;
        for (std::size_t push = 0; push < seen.size(); ++push) {
            const S expected = push == block ? S::LongStart
                               : push == block + 1 ? S::EightShort
                               : push == block + 2 ? S::LongStop
                                                   : S::OnlyLong;
            CHECK(seen[push] == expected);
        }
    }

    // A steady tone starting from silence switches once and then stays long.
    aac::BlockSwitcher switcher;
    S last = S::EightShort;
    for (unsigned i = 0; i < 20; ++i) {
        std::vector<double> segment(aac::kFrameSamples);
        for (std::size_t n = 0; n < segment.size(); ++n) {
            segment[n] = 0.5 * std::sin(0.13 * static_cast<double>(i * aac::kFrameSamples + n));
        }
        last = switcher.push(segment);
    }
    CHECK(last == S::OnlyLong);
    return 0;
}

// Known answers, computed apart from the code under test.
int known_access_units() {
    CHECK((aac::silent_access_unit(false, 8) == std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x06, 0x31, 0x0A, 0x5A, 0x5E}));
    CHECK((aac::silent_access_unit(true, 12) ==
           std::vector<std::uint8_t>{0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x82, 0x14, 0xB4, 0xB4, 0xBC}));

    // A whole super frame of silent mono audio at 8 kbit/s and 48 kHz without SBR.
    const std::vector<std::uint8_t> expected = {
        0xB6, 0x32, 0x40, 0x01, 0xC0, 0x2D, 0x03, 0xE0, 0x4E, 0x05, 0xE0, 0x00, 0x00, 0x00, 0x06, 0xA1,
        0x0A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5E, 0x0E, 0xFE, 0x00, 0x00, 0x00, 0x06,
        0xA1, 0x0A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5E, 0x0E, 0xFE, 0x00, 0x00, 0x00,
        0x06, 0xA1, 0x0A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5E, 0x0E, 0xFE, 0x00, 0x00,
        0x00, 0x06, 0x91, 0x0A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5E, 0x6F, 0x05, 0x00, 0x00,
        0x00, 0x06, 0x91, 0x0A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5E, 0x6F, 0x05, 0x00, 0x00,
        0x00, 0x06, 0x91, 0x0A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5E, 0x6F, 0x05, 0x30, 0x7B,
        0x81, 0x11, 0x74, 0xF5, 0x50, 0x0C, 0x2D, 0xBB,
    };
    dabplus::AudioParams p;
    p.sbr = false;
    p.stereo = false;
    std::vector<AccessUnit> aus;
    for (const std::size_t size : {15U, 15U, 15U, 14U, 14U, 14U}) {
        aus.push_back({aac::silent_access_unit(false, size)});
    }
    std::vector<std::uint8_t> frame;
    CHECK(dabplus::build_super_frame(p, 8, aus, frame).empty());
    CHECK(frame == expected);
    return 0;
}

}  // namespace

int main() {
    if (filter_bank() != 0 || known_access_units() != 0) {
        return 1;
    }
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
