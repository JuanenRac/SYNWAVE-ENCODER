// =============================================================================
// SYNWAVE - include/synwave/dab_test_units.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "synwave/dabplus_superframe.hpp"

namespace synwave::encoder::dabplus {

// Access units as opaque bytes, from a units file to a stream of super frames. Nothing here looks inside an access unit and
// no audio is coded. A units file holds one access unit after the other, each after its length in two bytes, high byte first
// (the file the DAB+ reader of SYNWAVE-TOOLS writes).

// Every test access unit carries this text, so that test data is never taken for audio.
constexpr std::string_view kTestUnitMark = "SYNWAVE TEST ACCESS UNIT, NOT AUDIO. ";

// The test access units of `superframes` super frames, of the sizes that fill them exactly. Each starts with the mark (cut where
// the unit is shorter) and ends with its number, so that it differs from its neighbours. `room` bytes are left
// free in each unit, for the programme associated data (pad_source.hpp). Empty when the settings or the room are not usable.
inline std::vector<AccessUnit> test_units(const AudioParams& p, unsigned bitrate_kbps, std::size_t superframes,
                                          std::size_t room = 0) {
    std::vector<AccessUnit> out;
    const std::size_t total = au_payload_bytes(p, bitrate_kbps);
    if (total == 0 || room >= total / access_units(p)) {
        return out;
    }
    const unsigned n = access_units(p);
    for (std::size_t f = 0; f < superframes; ++f) {
        for (unsigned i = 0; i < n; ++i) {
            const std::size_t size = total / n + (i < total % n ? 1 : 0) - room;
            const std::size_t number = out.size();
            AccessUnit au;
            for (std::size_t k = 0; k < size; ++k) {
                au.bytes.push_back(k < kTestUnitMark.size() ? static_cast<std::uint8_t>(kTestUnitMark[k])
                                                            : static_cast<std::uint8_t>(k * 13 + number * 71 + 5));
            }
            au.bytes.back() = static_cast<std::uint8_t>(number);  // units shorter than the mark differ too
            out.push_back(std::move(au));
        }
    }
    return out;
}

// The bytes of a units file. An access unit longer than 65535 bytes cannot be written and gives an empty result.
inline std::vector<std::uint8_t> write_units(const std::vector<AccessUnit>& units) {
    std::vector<std::uint8_t> out;
    for (const AccessUnit& au : units) {
        if (au.bytes.size() > 0xFFFF) {
            return {};
        }
        out.push_back(static_cast<std::uint8_t>(au.bytes.size() >> 8));
        out.push_back(static_cast<std::uint8_t>(au.bytes.size() & 0xFF));
        out.insert(out.end(), au.bytes.begin(), au.bytes.end());
    }
    return out;
}

// The access units of a units file. An empty string on success; otherwise `units` is left unchanged.
inline std::string read_units(const std::vector<std::uint8_t>& data, std::vector<AccessUnit>& units) {
    std::vector<AccessUnit> out;
    for (std::size_t at = 0; at < data.size();) {
        if (data.size() - at < 2) {
            return "the units file ends inside a length";
        }
        const std::size_t size = static_cast<std::size_t>(data[at]) << 8 | data[at + 1];
        at += 2;
        if (size == 0 || size > data.size() - at) {
            return "access unit " + std::to_string(out.size()) + " is empty or cut short";
        }
        const auto from = data.begin() + static_cast<std::ptrdiff_t>(at);
        out.push_back({std::vector<std::uint8_t>(from, from + static_cast<std::ptrdiff_t>(size))});
        at += size;
    }
    units = std::move(out);
    return std::string();
}

// The super frames that carry the access units in order. The units must make whole super frames of the right sizes.
// An empty string on success; otherwise `out` is left unchanged.
inline std::string pack_units(const AudioParams& p, unsigned bitrate_kbps, const std::vector<AccessUnit>& units,
                              std::vector<std::uint8_t>& out) {
    const std::string problem = validate(p);
    if (!problem.empty()) {
        return problem;
    }
    const std::size_t n = access_units(p);
    if (units.empty() || units.size() % n != 0) {
        return "the number of access units must be a multiple of " + std::to_string(n);
    }
    std::vector<std::uint8_t> stream;
    for (std::size_t at = 0; at < units.size(); at += n) {
        const auto from = units.begin() + static_cast<std::ptrdiff_t>(at);
        const std::vector<AccessUnit> group(from, from + static_cast<std::ptrdiff_t>(n));
        std::vector<std::uint8_t> frame;
        const std::string refused = build_super_frame(p, bitrate_kbps, group, frame);
        if (!refused.empty()) {
            return "super frame " + std::to_string(at / n) + ": " + refused;
        }
        stream.insert(stream.end(), frame.begin(), frame.end());
    }
    out = std::move(stream);
    return std::string();
}

// Reads a stream of whole super frames back into its access units, checking each one. Nothing is corrected.
inline std::string unpack_units(const std::vector<std::uint8_t>& stream, unsigned bitrate_kbps, std::vector<AccessUnit>& units) {
    const std::size_t size = subchannel_index(bitrate_kbps) * kRsLength;
    if (size == 0 || stream.empty() || stream.size() % size != 0) {
        return "the size does not match the bit rate";
    }
    std::vector<AccessUnit> out;
    for (std::size_t at = 0; at < stream.size(); at += size) {
        const auto from = stream.begin() + static_cast<std::ptrdiff_t>(at);
        SuperFrame frame;
        const std::string problem =
            read_super_frame(std::vector<std::uint8_t>(from, from + static_cast<std::ptrdiff_t>(size)), bitrate_kbps, frame);
        if (!problem.empty()) {
            return "super frame " + std::to_string(at / size) + ": " + problem;
        }
        for (AccessUnit& au : frame.aus) {
            out.push_back(std::move(au));
        }
    }
    units = std::move(out);
    return std::string();
}

}  // namespace synwave::encoder::dabplus
