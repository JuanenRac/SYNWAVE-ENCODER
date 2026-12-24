// =============================================================================
// SYNWAVE - include/synwave/dab_mp2.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace synwave::encoder::mp2 {

// The frame layer of classic DAB audio: MPEG audio Layer II as ETSI EN 300 401 (clause 7) uses it, at 48 kHz (a frame of
// 24 ms, one logical frame) or 24 kHz (48 ms, two logical frames). Only the header and the sizes are read. No audio is
// coded or decoded: the bit allocation, the CRCs, the scale factors and the samples need the tables of ISO/IEC 11172-3 and
// 13818-3, which are not part of this repository. The frames of an external Layer II encoder pass through unchanged.

enum class Mode : unsigned { Stereo = 0, JointStereo = 1, DualChannel = 2, SingleChannel = 3 };

struct Header {
    unsigned sample_rate_hz = 48000;  // 48000 or 24000
    unsigned bitrate_kbps = 64;
    Mode mode = Mode::Stereo;
};

// Bit rates of the header index 1 to 14.
constexpr std::array<unsigned, 14> kBitrates48k = {32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384};
constexpr std::array<unsigned, 14> kBitrates24k = {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};

inline unsigned bitrate_index(unsigned sample_rate_hz, unsigned bitrate_kbps) {
    const std::array<unsigned, 14>& table = sample_rate_hz == 24000 ? kBitrates24k : kBitrates48k;
    for (unsigned i = 0; i < table.size(); ++i) {
        if (table[i] == bitrate_kbps) {
            return i + 1;
        }
    }
    return 0;
}

inline std::string validate(const Header& h) {
    if (h.sample_rate_hz != 48000 && h.sample_rate_hz != 24000) {
        return "the sample rate must be 48000 or 24000 Hz";
    }
    if (bitrate_index(h.sample_rate_hz, h.bitrate_kbps) == 0) {
        return "Layer II has no such bit rate at this sample rate";
    }
    const bool single = h.mode == Mode::SingleChannel;
    if (h.sample_rate_hz == 48000) {
        if (!single && (h.bitrate_kbps == 32 || h.bitrate_kbps == 48 || h.bitrate_kbps == 56 || h.bitrate_kbps == 80)) {
            return "this bit rate is for a single channel only";
        }
        if (single && h.bitrate_kbps > 192) {
            return "this bit rate is not for a single channel";
        }
    }
    return std::string();
}

// Bytes of one audio frame: 24 ms at 48 kHz, 48 ms at 24 kHz. A logical frame of the sub-channel is 3 bytes per kbit/s.
inline std::size_t frame_bytes(const Header& h) { return static_cast<std::size_t>(h.sample_rate_hz == 24000 ? 6U : 3U) * h.bitrate_kbps; }

// Reads the four header bytes as DAB allows them: sync word, Layer II, CRC present, no padding, no emphasis.
inline std::string parse_header(const std::uint8_t* data, std::size_t size, Header& out) {
    if (size < 4 || data[0] != 0xFF || (data[1] & 0xF0) != 0xF0) {
        return "no sync word";
    }
    if ((data[1] & 0x06) != 0x04) {
        return "not Layer II";
    }
    if ((data[1] & 0x01) != 0) {
        return "DAB needs the CRC (protection bit 0)";
    }
    if ((data[2] & 0x0C) != 0x04) {
        return "the sample rate must be 48000 or 24000 Hz";
    }
    if ((data[2] & 0x02) != 0) {
        return "DAB frames have no padding";
    }
    if ((data[3] & 0x03) != 0) {
        return "DAB frames have no emphasis";
    }
    Header h;
    h.sample_rate_hz = (data[1] & 0x08) != 0 ? 48000 : 24000;
    const unsigned index = data[2] >> 4;
    if (index == 0 || index == 15) {
        return "free or bad bit rate index";
    }
    h.bitrate_kbps = (h.sample_rate_hz == 24000 ? kBitrates24k : kBitrates48k)[index - 1];
    h.mode = static_cast<Mode>(data[3] >> 6);
    const std::string problem = validate(h);
    if (!problem.empty()) {
        return problem;
    }
    out = h;
    return std::string();
}

constexpr std::string_view kTestFrameMark = "SYNWAVE TEST FRAME, NOT AUDIO";
constexpr std::size_t kTestMarkAt = 40;

// A test frame: a right header, then zeros (no bits allocated to any subband) and, where it fits, a text that says it is a
// test. It is not audio and its CRC is not computed. An empty string on success.
inline std::string test_frame(const Header& h, std::vector<std::uint8_t>& out) {
    const std::string problem = validate(h);
    if (!problem.empty()) {
        return problem;
    }
    std::vector<std::uint8_t> frame(frame_bytes(h), 0);
    frame[0] = 0xFF;
    frame[1] = h.sample_rate_hz == 48000 ? 0xFC : 0xF4;
    frame[2] = static_cast<std::uint8_t>(bitrate_index(h.sample_rate_hz, h.bitrate_kbps) << 4 | 0x04);
    frame[3] = static_cast<std::uint8_t>(static_cast<unsigned>(h.mode) << 6);
    if (frame.size() >= kTestMarkAt + kTestFrameMark.size() + 8) {
        for (std::size_t i = 0; i < kTestFrameMark.size(); ++i) {
            frame[kTestMarkAt + i] = static_cast<std::uint8_t>(kTestFrameMark[i]);
        }
    }
    out = std::move(frame);
    return std::string();
}

// Checks a stream of whole Layer II frames for a sub-channel of this bit rate: every header right and all alike in sample
// rate and bit rate. `frames` gets their number. An empty string on success.
inline std::string check_stream(const std::vector<std::uint8_t>& stream, unsigned bitrate_kbps, std::size_t& frames) {
    Header first;
    std::string problem = parse_header(stream.data(), stream.size(), first);
    if (!problem.empty()) {
        return "frame 0: " + problem;
    }
    std::size_t count = 0;
    for (std::size_t at = 0; at < stream.size(); ++count) {
        Header h;
        problem = parse_header(stream.data() + at, stream.size() - at, h);
        const std::string where = "frame " + std::to_string(count) + ": ";
        if (!problem.empty()) {
            return where + problem;
        }
        if (h.bitrate_kbps != bitrate_kbps) {
            return where + "its bit rate is not that of the sub-channel";
        }
        if (h.sample_rate_hz != first.sample_rate_hz) {
            return where + "the sample rate changes";
        }
        if (stream.size() - at < frame_bytes(h)) {
            return where + "cut short";
        }
        at += frame_bytes(h);
    }
    frames = count;
    return std::string();
}

}  // namespace synwave::encoder::mp2
