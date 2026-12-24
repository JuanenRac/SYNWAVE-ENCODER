// =============================================================================
// SYNWAVE - include/synwave/now_playing.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "synwave/dab_pad.hpp"

namespace synwave::encoder::pad {

// The dynamic label of what is playing, from a title that an audio stream or a playout program gives. The title is untrusted
// text: it is cleaned before it can go on air.

namespace detail {

// The characters of Windows 1252 in the codes 0x80 to 0x9F; the five that are not used become a blank.
inline constexpr std::uint16_t kWindows1252[32] = {
    0x20AC, 0x20,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x20,   0x017D, 0x20,
    0x20,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x20,   0x017E, 0x0178};

inline void append_utf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0U | (c >> 6)));
        out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0U | (c >> 12)));
        out.push_back(static_cast<char>(0x80U | ((c >> 6) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (c >> 18)));
        out.push_back(static_cast<char>(0x80U | ((c >> 12) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((c >> 6) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
    }
}

inline bool valid_utf8(std::string_view text) {
    std::uint32_t c = 0;
    for (std::size_t at = 0; at < text.size();) {
        if (!next_code_point(text, at, c)) {
            return false;
        }
    }
    return true;
}

}  // namespace detail

// One line of at most 128 bytes of UTF-8: text that is not UTF-8 is read as Windows 1252 (ISO Latin 1 with the quotes and
// dashes that players send in the codes 0x80 to 0x9F), control codes and runs of blanks become one blank, a byte order mark
// goes, and the cut falls between characters. It may be empty.
inline std::string clean_title(std::string_view raw) {
    if (raw.size() >= 3 && raw.substr(0, 3) == "\xEF\xBB\xBF") {
        raw.remove_prefix(3);
    }
    const bool utf8 = detail::valid_utf8(raw);
    std::string out;
    bool blank = false;
    for (std::size_t at = 0; at < raw.size();) {
        std::uint32_t c = 0;
        if (utf8) {
            detail::next_code_point(raw, at, c);
        } else {
            c = static_cast<std::uint8_t>(raw[at++]);
            if (c >= 0x80 && c <= 0x9F) {
                c = detail::kWindows1252[c - 0x80];
            }
        }
        if (c <= 0x20 || (c >= 0x7F && c <= 0x9F)) {
            blank = !out.empty();
            continue;
        }
        std::string next;
        if (blank) {
            next.push_back(' ');
        }
        detail::append_utf8(next, c);
        if (out.size() + next.size() > kDlsMaxBytes) {
            break;
        }
        out += next;
        blank = false;
    }
    return out;
}

// The message for a cleaned title. With DL Plus, "Artist - Title" gets the artist and title tags; anything else is sent
// without tags, as no guess is made about what it is.
inline Message title_message(const std::string& title, bool dl_plus, bool item_toggle) {
    Message m;
    m.text = title;
    m.item_toggle = item_toggle;
    m.item_running = true;
    const std::size_t dash = title.find(" - ");
    if (!dl_plus || dash == std::string::npos || dash == 0 || dash + 3 >= title.size()) {
        return m;
    }
    const auto characters = [&](std::size_t from, std::size_t to) {
        unsigned count = 0;
        for (std::size_t i = from; i < to; ++i) {
            count += (static_cast<std::uint8_t>(title[i]) & 0xC0U) != 0x80U ? 1U : 0U;
        }
        return count;
    };
    const unsigned artist = characters(0, dash);
    m.tags.push_back({kItemArtistType, 0, artist - 1});
    m.tags.push_back({kItemTitleType, artist + 3, characters(dash + 3, title.size()) - 1});
    return m;
}

}  // namespace synwave::encoder::pad
