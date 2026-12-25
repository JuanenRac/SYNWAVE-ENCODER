// =============================================================================
// SYNWAVE - include/synwave/dabplus_superframe.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "synwave/codec.hpp"

namespace synwave::encoder::dabplus {

// The DAB+ audio super frame of ETSI TS 102 563: header with its Fire code, access units with their CRC and the
// Reed-Solomon RS(120, 110) code with virtual interleaving. It packs access units that were already coded; no audio is coded
// here and no codec is included. A super frame covers 120 ms and is carried in five logical frames of the sub-channel.
// The reader checks a super frame and does not correct errors.

// At this bit rate and below the DAB+ audio of SYNWAVE always has SBR.
inline constexpr unsigned kSbrAlwaysKbps = 48;

struct AudioParams {
    bool dac_48k = true;          // decoder output rate: 48 kHz, or 32 kHz
    bool sbr = true;              // spectral band replication: the AAC core runs at half the output rate
    bool stereo = true;           // AAC core channels
    bool ps = false;              // parametric stereo: only with sbr and a mono core
    unsigned mpeg_surround = 0;   // 0 none, 1 5.1, 2 7.1, 7 other
};

constexpr std::size_t kRsData = 110;
constexpr std::size_t kRsParity = 10;
constexpr std::size_t kRsLength = kRsData + kRsParity;
constexpr unsigned kMaxSubchannelIndex = 24;  // 192 kbit/s

inline std::string validate(const AudioParams& p) {
    if (p.ps && (!p.sbr || p.stereo)) {
        return "parametric stereo needs SBR and a mono core";
    }
    if (p.mpeg_surround > 2 && p.mpeg_surround != 7) {
        return "MPEG surround configuration must be 0, 1, 2 or 7";
    }
    return std::string();
}

inline unsigned access_units(const AudioParams& p) {
    if (p.sbr) {
        return p.dac_48k ? 3 : 2;
    }
    return p.dac_48k ? 6 : 4;
}

// Where the first access unit starts: right after the header.
inline std::size_t first_au_start(unsigned num_aus) {
    return num_aus == 2 ? 5 : num_aus == 3 ? 6 : num_aus == 4 ? 8 : 11;
}

// The sub-channel index (bit rate over 8 kbit/s), or 0 when the bit rate cannot carry DAB+.
inline unsigned subchannel_index(unsigned bitrate_kbps) {
    return bitrate_kbps % 8 == 0 && bitrate_kbps >= 8 && bitrate_kbps <= 8 * kMaxSubchannelIndex ? bitrate_kbps / 8 : 0;
}

// Bytes that the access units of one super frame must add up to; 0 for settings that are not usable.
inline std::size_t au_payload_bytes(const AudioParams& p, unsigned bitrate_kbps) {
    const unsigned s = subchannel_index(bitrate_kbps);
    if (s == 0 || !validate(p).empty()) {
        return 0;
    }
    const unsigned n = access_units(p);
    return s * kRsData - first_au_start(n) - 2U * n;
}

// CRC of an access unit: polynomial x16 + x12 + x5 + 1, register starting at all ones, result inverted.
inline std::uint16_t au_crc(const std::uint8_t* data, std::size_t size) {
    static constexpr std::array<std::uint16_t, 256> table = [] {
        std::array<std::uint16_t, 256> out{};
        for (unsigned i = 0; i < 256; ++i) {
            unsigned crc = i << 8;
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc & 0x8000) != 0 ? (crc << 1) ^ 0x1021 : crc << 1;
            }
            out[i] = static_cast<std::uint16_t>(crc);
        }
        return out;
    }();
    std::uint16_t crc = 0xFFFF;
    for (std::size_t i = 0; i < size; ++i) {
        crc = static_cast<std::uint16_t>((crc << 8) ^ table[((crc >> 8) ^ data[i]) & 0xFF]);
    }
    return static_cast<std::uint16_t>(~crc);
}

// Fire code of the header: (x11 + 1)(x5 + x3 + x2 + x + 1), register starting at zero.
inline std::uint16_t fire_code(const std::uint8_t* data, std::size_t size) {
    std::uint16_t crc = 0;
    for (std::size_t i = 0; i < size; ++i) {
        crc = static_cast<std::uint16_t>(crc ^ (data[i] << 8));
        for (int bit = 0; bit < 8; ++bit) {
            crc = static_cast<std::uint16_t>((crc & 0x8000) != 0 ? (crc << 1) ^ 0x782F : crc << 1);
        }
    }
    return crc;
}

namespace detail {

constexpr std::size_t kFireBytes = 9;  // bytes 2 to 10

// Product in GF(256) with the field polynomial x8 + x4 + x3 + x2 + 1.
constexpr std::uint8_t multiply(std::uint8_t a, std::uint8_t b) {
    unsigned x = a;
    unsigned out = 0;
    for (unsigned y = b; y != 0; y >>= 1) {
        if ((y & 1U) != 0) {
            out ^= x;
        }
        x <<= 1;
        if ((x & 0x100U) != 0) {
            x ^= 0x11DU;
        }
    }
    return static_cast<std::uint8_t>(out);
}

// Coefficients of the code generator polynomial, the product of (x + alpha^i) for i from 0 to 9, highest power first.
constexpr std::array<std::uint8_t, kRsParity + 1> generator() {
    std::array<std::uint8_t, kRsParity + 1> g{};
    g[0] = 1;
    std::uint8_t root = 1;
    for (std::size_t i = 0; i < kRsParity; ++i) {
        for (std::size_t j = i + 1; j > 0; --j) {
            g[j] = static_cast<std::uint8_t>(g[j] ^ multiply(g[j - 1], root));
        }
        root = multiply(root, 2);
    }
    return g;
}

// Each feedback byte times the generator, without its first coefficient.
constexpr std::array<std::array<std::uint8_t, kRsParity>, 256> generator_products() {
    constexpr std::array<std::uint8_t, kRsParity + 1> g = generator();
    std::array<std::array<std::uint8_t, kRsParity>, 256> out{};
    for (unsigned value = 0; value < 256; ++value) {
        for (std::size_t i = 0; i < kRsParity; ++i) {
            out[value][i] = multiply(static_cast<std::uint8_t>(value), g[i + 1]);
        }
    }
    return out;
}

inline constexpr auto kGeneratorProducts = generator_products();

}  // namespace detail

// The 10 check bytes of 110 data bytes (systematic RS(120, 110), a shortened RS(255, 245)).
inline std::array<std::uint8_t, kRsParity> rs_parity(const std::array<std::uint8_t, kRsData>& data) {
    std::array<std::uint8_t, kRsParity> rest{};
    for (const std::uint8_t byte : data) {
        const auto& product = detail::kGeneratorProducts[static_cast<std::uint8_t>(byte ^ rest[0])];
        for (std::size_t i = 0; i + 1 < kRsParity; ++i) {
            rest[i] = static_cast<std::uint8_t>(rest[i + 1] ^ product[i]);
        }
        rest[kRsParity - 1] = product[kRsParity - 1];
    }
    return rest;
}

// Builds one super frame of 120 * (bitrate / 8) bytes. The access units must be as many as the settings ask for and add up to
// au_payload_bytes(). Returns an empty string on success; otherwise the problem, and `out` is left unchanged.
inline std::string build_super_frame(const AudioParams& p, unsigned bitrate_kbps, const std::vector<AccessUnit>& aus,
                                     std::vector<std::uint8_t>& out) {
    const std::string problem = validate(p);
    if (!problem.empty()) {
        return problem;
    }
    const unsigned s = subchannel_index(bitrate_kbps);
    if (s == 0) {
        return "bit rate must be a multiple of 8 kbit/s from 8 to 192";
    }
    const unsigned n = access_units(p);
    if (aus.size() != n) {
        return "the settings need " + std::to_string(n) + " access units";
    }
    std::size_t total = 0;
    for (const AccessUnit& au : aus) {
        if (au.bytes.empty()) {
            return "an access unit is empty";
        }
        total += au.bytes.size();
    }
    if (total != au_payload_bytes(p, bitrate_kbps)) {
        return "the access units must add up to " + std::to_string(au_payload_bytes(p, bitrate_kbps)) + " bytes, not " + std::to_string(total);
    }

    std::vector<std::uint8_t> frame(s * kRsLength, 0);
    frame[2] = static_cast<std::uint8_t>((p.dac_48k ? 0x40U : 0U) | (p.sbr ? 0x20U : 0U) | (p.stereo ? 0x10U : 0U) |
                                         (p.ps ? 0x08U : 0U) | p.mpeg_surround);
    std::size_t at = first_au_start(n);
    std::size_t bit = 24;  // the AU start positions follow the audio parameters, 12 bits each
    for (unsigned i = 0; i < n; ++i) {
        if (i > 0) {
            for (int b = 11; b >= 0; --b, ++bit) {
                if (((at >> b) & 1U) != 0) {
                    frame[bit / 8] = static_cast<std::uint8_t>(frame[bit / 8] | (0x80U >> (bit % 8)));
                }
            }
        }
        const std::vector<std::uint8_t>& data = aus[i].bytes;
        std::copy(data.begin(), data.end(), frame.begin() + static_cast<std::ptrdiff_t>(at));
        at += data.size();
        const std::uint16_t crc = au_crc(data.data(), data.size());
        frame[at++] = static_cast<std::uint8_t>(crc >> 8);
        frame[at++] = static_cast<std::uint8_t>(crc & 0xFF);
    }
    const std::uint16_t fire = fire_code(frame.data() + 2, detail::kFireBytes);
    frame[0] = static_cast<std::uint8_t>(fire >> 8);
    frame[1] = static_cast<std::uint8_t>(fire & 0xFF);
    for (unsigned row = 0; row < s; ++row) {
        std::array<std::uint8_t, kRsData> data{};
        for (std::size_t column = 0; column < kRsData; ++column) {
            data[column] = frame[column * s + row];
        }
        const std::array<std::uint8_t, kRsParity> parity = rs_parity(data);
        for (std::size_t column = 0; column < kRsParity; ++column) {
            frame[(kRsData + column) * s + row] = parity[column];
        }
    }
    out = std::move(frame);
    return std::string();
}

struct SuperFrame {
    AudioParams params;
    std::vector<AccessUnit> aus;
};

// Checks a super frame (Fire code, header, every AU CRC and every Reed-Solomon row) and unpacks it. Nothing is corrected.
// Returns an empty string on success; otherwise the problem, and `out` is left unchanged.
inline std::string read_super_frame(const std::vector<std::uint8_t>& frame, unsigned bitrate_kbps, SuperFrame& out) {
    const unsigned s = subchannel_index(bitrate_kbps);
    if (s == 0 || frame.size() != s * kRsLength) {
        return "the size does not match the bit rate";
    }
    const std::uint16_t fire = fire_code(frame.data() + 2, detail::kFireBytes);
    if (frame[0] != (fire >> 8) || frame[1] != (fire & 0xFF)) {
        return "bad Fire code";
    }
    for (unsigned row = 0; row < s; ++row) {
        std::array<std::uint8_t, kRsData> data{};
        for (std::size_t column = 0; column < kRsData; ++column) {
            data[column] = frame[column * s + row];
        }
        const std::array<std::uint8_t, kRsParity> parity = rs_parity(data);
        for (std::size_t column = 0; column < kRsParity; ++column) {
            if (frame[(kRsData + column) * s + row] != parity[column]) {
                return "Reed-Solomon check failed";
            }
        }
    }
    SuperFrame result;
    AudioParams& p = result.params;
    p.dac_48k = (frame[2] & 0x40) != 0;
    p.sbr = (frame[2] & 0x20) != 0;
    p.stereo = (frame[2] & 0x10) != 0;
    p.ps = (frame[2] & 0x08) != 0;
    p.mpeg_surround = frame[2] & 0x07U;
    if ((frame[2] & 0x80) != 0 || !validate(p).empty()) {
        return "bad audio parameters";
    }
    const unsigned n = access_units(p);
    const std::size_t end = s * kRsData;
    std::vector<std::size_t> starts = {first_au_start(n)};
    std::size_t bit = 24;
    for (unsigned i = 1; i < n; ++i) {
        std::size_t start = 0;
        for (int b = 0; b < 12; ++b, ++bit) {
            start = (start << 1) | ((frame[bit / 8] >> (7 - bit % 8)) & 1U);
        }
        starts.push_back(start);
    }
    starts.push_back(end);
    for (unsigned i = 0; i < n; ++i) {
        if (starts[i + 1] > end || starts[i + 1] < starts[i] + 3) {
            return "bad access unit positions";
        }
        const std::size_t size = starts[i + 1] - starts[i] - 2;
        const std::uint8_t* data = frame.data() + starts[i];
        const std::uint16_t crc = au_crc(data, size);
        if (data[size] != (crc >> 8) || data[size + 1] != (crc & 0xFF)) {
            return "bad access unit CRC";
        }
        result.aus.push_back({std::vector<std::uint8_t>(data, data + size)});
    }
    out = std::move(result);
    return std::string();
}

}  // namespace synwave::encoder::dabplus
