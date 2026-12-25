// =============================================================================
// SYNWAVE - include/synwave/aac_stages.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "synwave/aac_filterbank.hpp"

namespace synwave::encoder::aac {

// The first stages of an AAC encoder of SYNWAVE's own for DAB+ (the AAC syntax of ISO/IEC 14496-3, 960 samples for each
// access unit). THIS IS NOT AN AUDIO ENCODER YET: it makes access units that carry silence, and it has the filter bank and the
// quantiser on their own. There is no Huffman coding, no psychoacoustic model, no SBR and no parametric stereo, so no sound
// can be coded with it. HE-AAC may be covered by patents: see docs/CODEC_STAGES.md.

class BitWriter {
public:
    void put(unsigned value, unsigned bits) {
        while (bits > 0) {  // as many bits at a time as the last byte has room for
            if (used_ % 8 == 0) {
                bytes_.push_back(0);
            }
            const unsigned room = 8U - static_cast<unsigned>(used_ % 8);
            const unsigned take = bits < room ? bits : room;
            bits -= take;
            const unsigned part = (value >> bits) & ((1U << take) - 1U);
            bytes_.back() = static_cast<std::uint8_t>(bytes_.back() | (part << (room - take)));
            used_ += take;
        }
    }
    std::size_t bits() const { return used_; }
    const std::vector<std::uint8_t>& bytes() const { return bytes_; }

private:
    std::vector<std::uint8_t> bytes_;
    std::size_t used_ = 0;
};

// The identifiers of the syntactic elements used here.
constexpr unsigned kIdSce = 0;
constexpr unsigned kIdCpe = 1;
constexpr unsigned kIdFil = 6;
constexpr unsigned kIdEnd = 7;
constexpr unsigned kExtFillData = 1;
constexpr unsigned kFillByte = 0xA5;

namespace detail {

// A channel with no scale factor band: global gain, ics_info of a long window with max_sfb 0 and the three tool flags off.
inline void silent_channel(BitWriter& w) {
    w.put(0, 8);  // global_gain
    w.put(0, 1);  // ics_reserved_bit
    w.put(0, 2);  // window_sequence: only long
    w.put(0, 1);  // window_shape: sine
    w.put(0, 6);  // max_sfb
    w.put(0, 1);  // predictor_data_present
    w.put(0, 3);  // pulse, tns and gain control data present
}

// Fill elements until fewer than 7 bits are left between them, the end element (3 bits) and `size` bytes.
inline void fill_elements(BitWriter& w, std::size_t size) {
    while (size * 8 >= w.bits() + 3 + 7) {
        const std::size_t room = size * 8 - w.bits() - 3;
        if (room >= 15 + 8 * 14) {  // count 15 and one more byte of count: 14 to 269 bytes of payload
            const std::size_t count = std::min<std::size_t>((room - 15) / 8, 269);
            w.put(kIdFil, 3);
            w.put(15, 4);
            w.put(static_cast<unsigned>(count - 14), 8);
            w.put(kExtFillData, 4);
            w.put(0, 4);
            for (std::size_t i = 1; i < count; ++i) {
                w.put(kFillByte, 8);
            }
        } else {
            const std::size_t count = std::min<std::size_t>((room - 7) / 8, 14);
            w.put(kIdFil, 3);
            w.put(static_cast<unsigned>(count), 4);
            if (count > 0) {
                w.put(kExtFillData, 4);
                w.put(0, 4);
                for (std::size_t i = 1; i < count; ++i) {
                    w.put(kFillByte, 8);
                }
            }
        }
    }
}

}  // namespace detail

// An access unit (raw_data_block) of exactly `size` bytes that decodes to silence: the channel element, fill elements up to
// the size and the end. Empty when `size` is too small (4 bytes for one channel, 7 for two) or above 2048.
inline std::vector<std::uint8_t> silent_access_unit(bool stereo, std::size_t size) {
    BitWriter w;
    w.put(stereo ? kIdCpe : kIdSce, 3);
    w.put(0, 4);  // element_instance_tag
    if (stereo) {
        w.put(0, 1);  // common_window
        detail::silent_channel(w);
    }
    detail::silent_channel(w);
    if (size > 2048 || size * 8 < w.bits() + 3) {
        return {};
    }
    detail::fill_elements(w, size);
    w.put(kIdEnd, 3);
    std::vector<std::uint8_t> out = w.bytes();  // the last byte is already padded with zeros
    return out;
}

// The sine window of 2 * 960 samples.
inline double window(std::size_t n) { return std::sin(kPi * (static_cast<double>(n) + 0.5) / (2.0 * kFrameSamples)); }

// The forward transform of one long window with the sine shape: 1920 samples (the previous 960 and the new 960) to 960
// coefficients. Empty for another length. The filter bank with its window sequences is in aac_filterbank.hpp.
inline std::vector<double> mdct(const std::vector<double>& samples) {
    if (samples.size() != 2 * kFrameSamples) {
        return {};
    }
    std::vector<double> windowed(samples);
    for (std::size_t n = 0; n < windowed.size(); ++n) {
        windowed[n] *= window(n);
    }
    std::vector<double> out(kFrameSamples);
    detail::tables().long_transform.forward(windowed.data(), out.data());
    return out;
}

// The inverse, windowed: 1920 samples to add to those of the neighbouring frames, half over half.
inline std::vector<double> imdct(const std::vector<double>& coefficients) {
    if (coefficients.size() != kFrameSamples) {
        return {};
    }
    std::vector<double> out(2 * kFrameSamples);
    detail::tables().long_transform.inverse(coefficients.data(), out.data());
    for (std::size_t n = 0; n < out.size(); ++n) {
        out[n] *= window(n);
    }
    return out;
}

constexpr int kScaleFactorOffset = 100;
constexpr int kMaxQuantised = 8191;

// The non-uniform quantiser: a coefficient with a scale factor to an integer, limited to 8191 either way.
inline int quantise(double coefficient, int scale_factor) {
    const double scaled = std::abs(coefficient) * std::pow(2.0, -0.25 * (scale_factor - kScaleFactorOffset));
    const double value = std::pow(scaled, 0.75) + 0.4054;
    const int magnitude = value >= kMaxQuantised ? kMaxQuantised : static_cast<int>(value);
    return coefficient < 0 ? -magnitude : magnitude;
}

// What a decoder makes of it.
inline double dequantise(int value, int scale_factor) {
    const double magnitude = std::pow(static_cast<double>(std::abs(value)), 4.0 / 3.0) *
                             std::pow(2.0, 0.25 * (scale_factor - kScaleFactorOffset));
    return value < 0 ? -magnitude : magnitude;
}

}  // namespace synwave::encoder::aac
