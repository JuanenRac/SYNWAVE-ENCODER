// =============================================================================
// SYNWAVE - include/synwave/pad_source.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "synwave/aac_stages.hpp"
#include "synwave/dab_test_units.hpp"
#include "synwave/mot.hpp"
#include "synwave/slide_fit.hpp"

// The programme associated data of a file of DAB+ super frames: the label from the metadata of what is playing, the
// pictures of a folder, and both put into the access units (ETSI TS 102 563, clause 5.4).
namespace synwave::encoder::pad {

// What is playing. `text` is used as it is when there is neither artist nor title.
struct NowPlaying {
    std::string artist;
    std::string title;
    std::string text;
};

namespace detail {

// UTF-8 text stays as it is; anything else is taken as ISO Latin 1, which stream metadata often is. Control codes become
// spaces and the blanks at both ends go.
inline std::string clean(std::string_view value) {
    bool utf8 = true;
    for (std::size_t at = 0; utf8 && at < value.size();) {
        std::uint32_t c = 0;
        utf8 = next_code_point(value, at, c);
    }
    std::string out;
    for (std::size_t at = 0; at < value.size();) {
        std::uint32_t c = static_cast<std::uint8_t>(value[at]);
        const std::size_t from = at;
        if (utf8) {
            next_code_point(value, at, c);
        } else {
            ++at;
        }
        if (c < 0x20 || (c >= 0x7F && c <= 0x9F)) {
            out += ' ';
        } else if (utf8) {
            out += value.substr(from, at - from);
        } else if (c < 0x80) {
            out += static_cast<char>(c);
        } else {
            out += static_cast<char>(0xC0U | (c >> 6));
            out += static_cast<char>(0x80U | (c & 0x3FU));
        }
    }
    return std::string(text::trim(out));
}

inline std::size_t characters_of(std::string_view value) {
    std::size_t count = 0;
    for (const char c : value) {
        count += (static_cast<std::uint8_t>(c) & 0xC0U) != 0x80U ? 1U : 0U;
    }
    return count;
}

// "Artist - Title" is split at the first " - "; anything else is only a text.
inline NowPlaying split_line(std::string_view line) {
    NowPlaying out;
    const std::string value = clean(line);
    const std::size_t dash = value.find(" - ");
    if (dash == std::string::npos) {
        out.text = value;
    } else {
        out.artist = std::string(text::trim(std::string_view(value).substr(0, dash)));
        out.title = std::string(text::trim(std::string_view(value).substr(dash + 3)));
    }
    return out;
}

}  // namespace detail

// Reads the metadata of what is playing, in one of three forms: lines `artist = ...`, `title = ...` or `text = ...`; the
// block of a stream, `StreamTitle='Artist - Title';`; or one line, `Artist - Title`. '#' starts a comment line. An empty
// string on success; otherwise the problem, and `out` is left unchanged.
inline std::string parse_now_playing(std::string_view source, NowPlaying& out) {
    if (source.substr(0, 3) == "\xEF\xBB\xBF") {
        source.remove_prefix(3);
    }
    NowPlaying found;
    constexpr std::string_view kStream = "StreamTitle='";
    const std::size_t stream = source.find(kStream);
    if (stream != std::string_view::npos) {
        const std::string_view rest = source.substr(stream + kStream.size());
        std::size_t end = rest.find("';");
        if (end == std::string_view::npos) {
            end = rest.rfind('\'');
        }
        if (end == std::string_view::npos) {
            return "the StreamTitle has no closing quote";
        }
        found = detail::split_line(rest.substr(0, end));
    } else {
        const std::vector<text::Line> lines = text::lines_of(source);
        std::string key;
        std::string_view value;
        const auto known = [](const std::string& name) { return name == "artist" || name == "title" || name == "text"; };
        if (!lines.empty() && text::split_pair(lines.front().content, key, value) && known(key)) {
            for (const text::Line& line : lines) {
                if (!text::split_pair(line.content, key, value) || !known(key)) {
                    return "line " + std::to_string(line.number) + ": expected artist, title or text";
                }
                (key == "artist" ? found.artist : key == "title" ? found.title : found.text) = detail::clean(value);
            }
        } else if (lines.size() == 1) {
            found = detail::split_line(lines.front().content);
        } else if (!lines.empty()) {
            return "expected one line, or lines of artist, title or text";
        }
    }
    if (found.artist.empty() && found.title.empty() && found.text.empty()) {
        return "the metadata names nothing";
    }
    out = std::move(found);
    return std::string();
}

// The label of what is playing, "Artist - Title", cut to kDlsMaxBytes at a character, with the DL Plus tags of the artist
// and the title when asked for.
inline Message message_of(const NowPlaying& now, bool dl_plus) {
    Message out;
    out.item_running = true;
    if (now.artist.empty() && now.title.empty()) {
        out.text = now.text;
    } else {
        out.text = now.artist;
        if (!now.artist.empty() && !now.title.empty()) {
            out.text += " - ";
        }
        out.text += now.title;
    }
    if (out.text.size() > kDlsMaxBytes) {
        std::size_t end = kDlsMaxBytes;
        while (end > 0 && (static_cast<std::uint8_t>(out.text[end]) & 0xC0U) == 0x80U) {
            --end;
        }
        out.text.resize(end);
    }
    if (!dl_plus) {
        return out;
    }
    const std::size_t total = detail::characters_of(out.text);
    const auto tag = [&out, total](unsigned type, std::size_t start, std::size_t count) {
        if (count != 0 && start < total) {
            out.tags.push_back({type, static_cast<unsigned>(start), static_cast<unsigned>(std::min(count, total - start) - 1)});
        }
    };
    const std::size_t artist = detail::characters_of(now.artist);
    tag(kItemArtistType, 0, artist);
    tag(kItemTitleType, artist == 0 ? 0 : artist + 3, detail::characters_of(now.title));
    return out;
}

// The whole of a small file; false when it cannot be read or is larger than `limit`.
inline bool load_file(const std::filesystem::path& file, std::size_t limit, std::vector<std::uint8_t>& out) {
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (error || size > limit) {
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// Queues every .jpg, .jpeg and .png of a folder, in the order of their names. The transport id of a picture comes from its
// name and bytes, so another picture gets another one. With `fit` a picture too large for a slide is converted (slide_fit.hpp).
// `count` gets the number of pictures. An empty string on success.
inline std::string queue_pictures(const std::filesystem::path& folder, PadSchedule& schedule, std::size_t& count, bool fit = false) {
    std::error_code error;
    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        std::string extension = it->path().extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension == ".jpg" || extension == ".jpeg" || extension == ".png") {
            files.push_back(it->path());
        }
    }
    if (error) {
        return "cannot read the folder of the pictures";
    }
    if (files.empty()) {
        return "the folder has no .jpg, .jpeg or .png picture";
    }
    std::sort(files.begin(), files.end());
    MotEncoder mot;
    std::vector<PadGroup> all;
    for (const std::filesystem::path& file : files) {
        std::string name;  // ASCII, at most 100 bytes
        for (const auto c : file.filename().u8string()) {
            const auto byte = static_cast<unsigned char>(c);
            name += byte >= 0x20 && byte < 0x7F ? static_cast<char>(byte) : '_';
        }
        name = name.substr(name.size() > 100 ? name.size() - 100 : 0);
        std::vector<std::uint8_t> image;
        const std::size_t limit = fit ? kSourceMaxBytes : kSlideMaxBytes;
        if (!load_file(file, limit, image)) {
            return name + ": cannot be read or is larger than " + std::to_string(limit) + " bytes";
        }
        if (fit) {
            FittedSlide fitted;
            const std::string problem = fit_slide(image, fitted);
            if (!problem.empty()) {
                return name + ": " + problem;
            }
            image = std::move(fitted.bytes);
        }
        std::vector<std::uint8_t> identity(name.begin(), name.end());
        identity.insert(identity.end(), image.begin(), image.end());
        const std::vector<PadGroup> groups = mot.encode(image, name, dabplus::au_crc(identity.data(), identity.size()));
        if (groups.empty()) {
            return name + ": not a JPEG or PNG picture";
        }
        all.insert(all.end(), groups.begin(), groups.end());
    }
    if (!schedule.queue(all)) {
        return "the slideshow needs variable size X-PAD";
    }
    count = files.size();
    return std::string();
}

// The largest PAD field of these settings.
inline std::size_t largest_pad_field(const PadSettings& settings) { return largest_pad_field(settings, settings.subfields); }

// Super frames whose access units carry silence, with the PAD of `schedule` when there is one (`settings` are those it
// was configured with). An empty string on success; otherwise `out` is left unchanged.
inline std::string silent_super_frames(const dabplus::AudioParams& p, unsigned bitrate_kbps, std::size_t superframes,
                                       PadSchedule* schedule, const PadSettings& settings, std::vector<std::uint8_t>& out) {
    const std::size_t total = dabplus::au_payload_bytes(p, bitrate_kbps);
    if (total == 0) {
        return "the DAB+ settings cannot be used";
    }
    const std::size_t n = dabplus::access_units(p);
    constexpr std::size_t kSilence = 7;  // the shortest silent unit of two channels
    if (total / n < kSilence + (schedule != nullptr ? largest_pad_field(settings) + 2 : 0)) {
        return "the access units of this bit rate are too short for the PAD: use a smaller X-PAD sub-field";
    }
    std::vector<std::uint8_t> stream;
    for (std::size_t f = 0; f < superframes; ++f) {
        std::vector<AccessUnit> units;
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t size = total / n + (i < total % n ? 1 : 0);
            std::vector<std::uint8_t> unit;
            if (schedule != nullptr) {
                unit = data_stream_element(schedule->next_pad_field());
            }
            const std::vector<std::uint8_t> silence = aac::silent_access_unit(p.stereo, size - unit.size());
            unit.insert(unit.end(), silence.begin(), silence.end());
            units.push_back({std::move(unit)});
        }
        std::vector<std::uint8_t> frame;
        const std::string problem = dabplus::build_super_frame(p, bitrate_kbps, units, frame);
        if (!problem.empty()) {
            return problem;
        }
        stream.insert(stream.end(), frame.begin(), frame.end());
    }
    out = std::move(stream);
    return std::string();
}

// Super frames from coded access units that leave room for the PAD: each super frame must be short of its size by at least
// the largest PAD field plus 2 bytes for every access unit. A data_stream_element with the PAD goes before each unit; the
// room that is left over is zeros ahead of the X-PAD, which a receiver skips. An empty string on success; otherwise `out`
// is left unchanged (the schedule has moved on).
inline std::string pack_units_with_pad(const dabplus::AudioParams& p, unsigned bitrate_kbps, const std::vector<AccessUnit>& units,
                                       PadSchedule& schedule, const PadSettings& settings, std::vector<std::uint8_t>& out) {
    constexpr std::size_t kLargestElement = 254;  // bytes of data that one element of this kind takes here
    const std::size_t total = dabplus::au_payload_bytes(p, bitrate_kbps);
    if (total == 0) {
        return "the DAB+ settings cannot be used";
    }
    const std::size_t n = dabplus::access_units(p);
    if (units.empty() || units.size() % n != 0) {
        return "the number of access units must be a multiple of " + std::to_string(n);
    }
    const std::size_t needed = n * (largest_pad_field(settings) + 2);
    std::vector<AccessUnit> with_pad;
    for (std::size_t at = 0; at < units.size(); at += n) {
        const std::string where = "super frame " + std::to_string(at / n) + ": ";
        std::size_t used = 0;
        for (std::size_t i = 0; i < n; ++i) {
            used += units[at + i].bytes.size();
        }
        if (used > total || total - used < needed) {
            return where + "the access units must leave " + std::to_string(needed) + " bytes free for the PAD";
        }
        std::vector<std::vector<std::uint8_t>> fields;
        std::size_t spare = total - used;
        for (std::size_t i = 0; i < n; ++i) {
            std::vector<std::uint8_t> field = schedule.next_pad_field();
            if (field.empty()) {
                field = {0x00, 0x00};  // F-PAD without X-PAD: nothing to send
            }
            spare -= field.size() + 2;
            fields.push_back(std::move(field));
        }
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t zeros = std::min(spare / (n - i), kLargestElement - fields[i].size());  // shared evenly
            fields[i].insert(fields[i].begin(), zeros, 0);
            spare -= zeros;
            AccessUnit unit{data_stream_element(fields[i])};
            unit.bytes.insert(unit.bytes.end(), units[at + i].bytes.begin(), units[at + i].bytes.end());
            with_pad.push_back(std::move(unit));
        }
        if (spare != 0) {
            return where + "the access units leave more room than the PAD fields can fill";
        }
    }
    return dabplus::pack_units(p, bitrate_kbps, with_pad, out);
}

}  // namespace synwave::encoder::pad
