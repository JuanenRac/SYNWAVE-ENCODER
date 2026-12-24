// =============================================================================
// SYNWAVE - include/synwave/sdp.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

#include "synwave/text_config.hpp"

namespace synwave::encoder::input {

// What a session description (RFC 8866) says about one AES67 or other L16 / L24 audio stream over RTP. Only the first audio
// stream is read. The media clock it may name (PTP) is not followed: the drift compensation of the input takes care of the
// difference between the two clocks.
struct SdpStream {
    std::string address;  // numeric IPv4, unicast or multicast
    unsigned port = 0;
    unsigned payload_type = 0;
    unsigned bits = 0;  // 16 or 24
    unsigned channels = 0;
};

// An empty string on success; otherwise `out` is left unchanged.
inline std::string parse_sdp(std::string_view source, SdpStream& out) {
    SdpStream s;
    std::string session_address;
    std::string media_address;
    bool media = false;
    bool other_media = false;
    const auto word = [](std::string_view& rest) {
        const std::size_t end = std::min(rest.find_first_of(" /"), rest.size());
        const std::string_view found = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        return found;
    };
    for (std::size_t at = 0; at < source.size();) {
        const std::size_t end = std::min(source.find('\n', at), source.size());
        std::string_view line = text::trim(source.substr(at, end - at));
        at = end + 1;
        if (line.size() < 2 || line[1] != '=') {
            continue;
        }
        const char kind = line[0];
        line.remove_prefix(2);
        unsigned long number = 0;
        if (kind == 'm') {
            if (media) {
                other_media = true;
            } else if (word(line) == "audio") {
                media = true;
                if (!text::to_unsigned(word(line), 10, 65535UL, number) || number == 0 || word(line) != "RTP") {
                    return "the audio stream must be RTP with a port";
                }
                s.port = static_cast<unsigned>(number);
                word(line);  // AVP
                if (!text::to_unsigned(word(line), 10, 127UL, number)) {
                    return "the audio stream names no payload type";
                }
                s.payload_type = static_cast<unsigned>(number);
            }
        } else if (kind == 'c' && !other_media) {
            if (word(line) != "IN" || word(line) != "IP4") {
                return "only IPv4 streams are taken";
            }
            (media ? media_address : session_address) = std::string(word(line));
        } else if (kind == 'a' && media && !other_media && line.substr(0, 7) == "rtpmap:") {
            line.remove_prefix(7);
            if (!text::to_unsigned(word(line), 10, 127UL, number) || number != s.payload_type) {
                continue;
            }
            const std::string_view format = word(line);
            s.bits = format == "L16" ? 16 : format == "L24" ? 24 : 0;
            if (s.bits == 0) {
                return "the stream must be L16 or L24";
            }
            if (!text::to_unsigned(word(line), 10, 1000000UL, number) || number != 48000) {
                return "the stream must be at 48000 Hz";
            }
            s.channels = 1;
            if (!line.empty()) {
                if (!text::to_unsigned(word(line), 10, 8UL, number) || number == 0) {
                    return "the stream must have 1 to 8 channels";
                }
                s.channels = static_cast<unsigned>(number);
            }
        }
    }
    s.address = media_address.empty() ? session_address : media_address;
    if (!media || s.bits == 0 || s.address.empty()) {
        return "the description needs an audio stream with an address and an L16 or L24 rtpmap";
    }
    out = std::move(s);
    return std::string();
}

}  // namespace synwave::encoder::input
