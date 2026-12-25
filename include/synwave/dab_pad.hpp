// =============================================================================
// SYNWAVE - include/synwave/dab_pad.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "synwave/dabplus_superframe.hpp"
#include "synwave/ebu_latin.hpp"
#include "synwave/text_config.hpp"

namespace synwave::encoder::pad {

// Programme associated data that carries text: the dynamic label (ETSI EN 300 401, clause 7.4) and the DL Plus tags command
// (ETSI TS 102 980), sent in the X-PAD and F-PAD of each audio frame or access unit. One X-PAD data sub-field per field
// unless the settings ask for more (variable size X-PAD: up to four, each with its contents indicator).
// For DAB+ the PAD field goes in a data_stream_element at the start of the access unit (ETSI TS 102 563, clause 5.4).

constexpr std::size_t kDlsMaxBytes = 128;
constexpr std::size_t kDlsSegmentBytes = 16;
constexpr std::size_t kMaxTags = 4;
constexpr unsigned kMaxSubfields = 4;  // contents indicators of one variable size X-PAD
constexpr unsigned kMaxElementTag = 15;

constexpr unsigned kDummyType = 0;  // DL Plus content types used by name here; the others are given by number
constexpr unsigned kItemTitleType = 1;
constexpr unsigned kItemArtistType = 4;

enum class XPad { Short, Variable };
enum class Charset : std::uint8_t { EbuLatin = 0, Utf8 = 15 };  // values of ETSI TS 101 756, table 1

struct PadSettings {
    XPad xpad = XPad::Variable;
    unsigned subfield_bytes = 16;  // variable size X-PAD only: 4, 6, 8, 12, 16, 24, 32 or 48
    Charset charset = Charset::Utf8;
    bool dl_plus = false;  // send DL Plus tag commands after each label
    unsigned subfields = 1;  // variable size X-PAD only: data sub-fields in one PAD field, 1 to 4
};

// One data sub-field of the X-PAD: its contents indicator (length code and application type) and its bytes.
struct SubField {
    std::uint8_t indicator = 0;
    std::vector<std::uint8_t> bytes;
};

// The PAD field of one or more variable size sub-fields: the list of contents indicators, its end marker when there are fewer
// than four, and the sub-fields, all sent in reverse order ahead of the F-PAD. Empty without sub-fields.
inline std::vector<std::uint8_t> variable_pad_field(const std::vector<SubField>& subfields) {
    std::vector<std::uint8_t> field;
    if (subfields.empty() || subfields.size() > kMaxSubfields) {
        return field;
    }
    for (const SubField& subfield : subfields) {
        field.push_back(subfield.indicator);
    }
    if (subfields.size() < kMaxSubfields) {
        field.push_back(0);
    }
    for (const SubField& subfield : subfields) {
        field.insert(field.end(), subfield.bytes.begin(), subfield.bytes.end());
    }
    std::reverse(field.begin(), field.end());
    field.push_back(0x20);  // F-PAD type 00, variable size X-PAD
    field.push_back(0x02);  // contents indicator present
    return field;
}

// The largest PAD field of these settings with at most `subfields` sub-fields.
inline std::size_t largest_pad_field(const PadSettings& settings, unsigned subfields) {
    if (settings.xpad == XPad::Short) {
        return 6;
    }
    return subfields * static_cast<std::size_t>(settings.subfield_bytes) + std::min(subfields + 1, kMaxSubfields) + 2;
}

// One DL Plus tag, with the markers as the standard codes them: `start` is the first character of the object (from 0) and
// `length` the number of characters that follow it. Characters are counted, not bytes.
struct Tag {
    unsigned content_type = kDummyType;
    unsigned start = 0;
    unsigned length = 0;
};

struct Message {
    std::string text;
    std::vector<Tag> tags;      // DL Plus only; none sends the dummy tag
    bool item_toggle = false;   // inverted by the caller when a new programme item starts
    bool item_running = false;  // false while the item is interrupted, or when items are not signalled
};

namespace detail {

// Reads one UTF-8 character at `at`; false for a malformed, overlong or surrogate sequence.
inline bool next_code_point(std::string_view text, std::size_t& at, std::uint32_t& out) {
    const auto first = static_cast<std::uint8_t>(text[at]);
    std::size_t length = 1;
    std::uint32_t value = first;
    std::uint32_t lowest = 0;
    if (first >= 0x80) {
        if ((first & 0xE0) == 0xC0) {
            length = 2;
            value = first & 0x1FU;
            lowest = 0x80;
        } else if ((first & 0xF0) == 0xE0) {
            length = 3;
            value = first & 0x0FU;
            lowest = 0x800;
        } else if ((first & 0xF8) == 0xF0) {
            length = 4;
            value = first & 0x07U;
            lowest = 0x10000;
        } else {
            return false;
        }
    }
    if (length > text.size() - at) {
        return false;
    }
    for (std::size_t i = 1; i < length; ++i) {
        const auto byte = static_cast<std::uint8_t>(text[at + i]);
        if ((byte & 0xC0) != 0x80) {
            return false;
        }
        value = (value << 6) | (byte & 0x3FU);
    }
    if (value < lowest || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        return false;
    }
    at += length;
    out = value;
    return true;
}

constexpr std::uint32_t kLineBreak = 0x0A;
constexpr std::uint32_t kEndOfHeadline = 0x0B;
constexpr std::uint32_t kWordBreak = 0x1F;

}  // namespace detail

// An empty string when the text can be sent as a dynamic label; otherwise the problem. `characters` gets the number of
// characters on success.
inline std::string validate_text(std::string_view text, Charset charset, std::size_t& characters) {
    // In UTF-8 the limit of 128 bytes is on the text itself; in EBU Latin every character is one byte.
    if (text.empty() || text.size() > (charset == Charset::Utf8 ? kDlsMaxBytes : 4 * kDlsMaxBytes)) {
        return "the label must be 1 to 128 bytes";
    }
    std::size_t count = 0;
    std::size_t line = 0;
    std::size_t line_breaks = 0;
    std::size_t displayed = 0;
    bool headline_ended = false;
    bool long_line = false;
    for (std::size_t at = 0; at < text.size();) {
        std::uint32_t c = 0;
        if (!detail::next_code_point(text, at, c)) {
            return "the label is not valid UTF-8";
        }
        ++count;
        if (charset == Charset::EbuLatin && ebu::code_of(c) < 0 && (c >= 0x20 && !(c >= 0x7F && c <= 0x9F))) {
            return "the label has a character that EBU Latin does not have: use UTF-8";
        }
        if (c == detail::kEndOfHeadline) {
            if (headline_ended) {
                return "the label can end its headline only once";
            }
            headline_ended = true;
            if (long_line || line > 16 || displayed > 32 || line_breaks > 1) {
                return "a headline is at most two lines of 16 characters with one line break";
            }
        } else if (c == detail::kLineBreak) {
            long_line = long_line || line > 16;
            line = 0;
            ++line_breaks;
        } else if (c != detail::kWordBreak) {
            if (c < 0x20 || (c >= 0x7F && c <= 0x9F)) {
                return "the label has a control code that is not allowed";
            }
            ++line;
            ++displayed;
        }
    }
    if (charset == Charset::EbuLatin && count > kDlsMaxBytes) {
        return "the label must be 1 to 128 bytes";
    }
    characters = count;
    return std::string();
}

// The bytes of a label in the character set it is sent in: UTF-8 as it is, or one EBU Latin code a character.
inline std::string encode_label(std::string_view text, Charset charset) {
    if (charset == Charset::Utf8) {
        return std::string(text);
    }
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        std::uint32_t c = 0;
        if (!detail::next_code_point(text, at, c)) {
            break;
        }
        const int code = ebu::code_of(c);
        out.push_back(static_cast<char>(code < 0 ? '?' : code));
    }
    return out;
}

// A title of unknown origin made safe for EBU Latin: a character the repertoire lacks becomes the nearest one it has.
inline std::string to_ebu_repertoire(std::string_view text) {
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t from = at;
        std::uint32_t c = 0;
        if (!detail::next_code_point(text, at, c)) {
            break;
        }
        if (ebu::code_of(c) >= 0) {
            out.append(text.substr(from, at - from));
        } else {
            out.push_back(static_cast<char>(ebu::substitute(c)));
        }
    }
    return out;
}

inline std::string validate(const PadSettings& settings) {
    constexpr unsigned sizes[] = {4, 6, 8, 12, 16, 24, 32, 48};
    if (settings.xpad == XPad::Variable && std::find(std::begin(sizes), std::end(sizes), settings.subfield_bytes) == std::end(sizes)) {
        return "the X-PAD sub-field must be 4, 6, 8, 12, 16, 24, 32 or 48 bytes";
    }
    if (settings.subfields < 1 || settings.subfields > kMaxSubfields || (settings.xpad == XPad::Short && settings.subfields != 1)) {
        return "subfields is 1 to 4, and 1 with short X-PAD";
    }
    return std::string();
}

// Content types that a tag may carry: 24 is not used in DL Plus, 54, 55 and 64 upwards are reserved.
inline bool usable_content_type(unsigned type) { return type <= 63 && type != 24 && type != 54 && type != 55; }

// Checks tags against a label of `characters` characters. Descriptor types (59 to 63) follow the tag they describe.
inline std::string validate_tags(const std::vector<Tag>& tags, std::size_t characters) {
    if (tags.size() > kMaxTags) {
        return "a label takes at most 4 DL Plus tags";
    }
    bool parent = false;
    for (const Tag& tag : tags) {
        if (!usable_content_type(tag.content_type)) {
            return "DL Plus content type not usable";
        }
        if (tag.content_type == kDummyType) {
            if (tag.start != 0 || tag.length != 0) {
                return "the dummy tag has start and length 0";
            }
            continue;
        }
        if (tag.start >= characters || tag.length >= characters - tag.start) {
            return "a DL Plus tag reaches past the end of the label";
        }
        if (tag.content_type < 59) {
            parent = true;
        } else if (!parent) {
            return "a descriptor tag needs the tag it describes before it";
        }
    }
    return std::string();
}

// One X-PAD data group of the dynamic label: two prefix bytes, the field and the CRC.
inline std::vector<std::uint8_t> data_group(std::uint8_t prefix0, std::uint8_t prefix1, const std::uint8_t* field, std::size_t size) {
    std::vector<std::uint8_t> group = {prefix0, prefix1};
    group.insert(group.end(), field, field + size);
    const std::uint16_t crc = dabplus::au_crc(group.data(), group.size());  // same CRC as the access units
    group.push_back(static_cast<std::uint8_t>(crc >> 8));
    group.push_back(static_cast<std::uint8_t>(crc & 0xFF));
    return group;
}

// The data_stream_element that carries a PAD field as the first element of an AAC access unit. `element_tag` is the one of
// the audio element it goes with. Nothing for an empty PAD field, an element tag above 15 or a field too long for one.
inline std::vector<std::uint8_t> data_stream_element(const std::vector<std::uint8_t>& pad_field, unsigned element_tag = 0) {
    if (pad_field.empty() || pad_field.size() > 254 || element_tag > kMaxElementTag) {
        return {};
    }
    std::vector<std::uint8_t> out = {static_cast<std::uint8_t>(0x80U | (element_tag << 1)), static_cast<std::uint8_t>(pad_field.size())};
    out.insert(out.end(), pad_field.begin(), pad_field.end());
    return out;
}

// Turns a label and its tags into the PAD field of one audio frame or access unit after another, repeating them until they
// change. The whole label is sent before its DL Plus command. Not thread safe.
class Inserter {
   public:
    // Takes new settings and forgets the current label. On a problem nothing changes.
    std::string configure(const PadSettings& settings) {
        std::string problem = validate(settings);
        if (problem.empty()) {
            settings_ = settings;
            stop();
        }
        return problem;
    }

    // Sends this label from now on. Setting what is already being sent does not restart it. On a problem nothing changes.
    std::string set_message(const Message& message) {
        std::size_t characters = 0;
        std::string problem = validate_text(message.text, settings_.charset, characters);
        if (problem.empty() && !settings_.dl_plus && !message.tags.empty()) {
            problem = "DL Plus is off in the settings";
        }
        if (problem.empty()) {
            problem = validate_tags(message.tags, characters);
        }
        if (!problem.empty()) {
            return problem;
        }
        const std::string bytes = encode_label(message.text, settings_.charset);
        const bool new_label = !has_label_ || bytes != label_ || settings_.charset != label_charset_;
        if (new_label) {
            label_toggle_ = sent_label_ ? !label_toggle_ : false;
            sent_label_ = true;
            has_label_ = true;
            label_ = bytes;
            label_charset_ = settings_.charset;
            if (command_ == std::vector<std::uint8_t>{0x01}) {
                command_ = {0x00};  // a clear display after this label is another command
            }
        }
        std::vector<std::vector<std::uint8_t>> groups = label_groups();
        if (settings_.dl_plus) {
            groups.push_back(tags_group(message));
        }
        replace(std::move(groups));
        return std::string();
    }

    // Asks receivers to remove the label, until a new one is set.
    void clear_display() {
        has_label_ = false;
        const std::uint8_t toggle = next_command_toggle({0x01});
        replace({data_group(static_cast<std::uint8_t>(toggle | 0x70U | 0x01U), 0, nullptr, 0)});
    }

    // Sends no PAD any more.
    void stop() {
        has_label_ = false;
        replace({});
    }

    // True between two repetitions: nothing is being sent, or the next field starts the label again.
    bool at_cycle_start() const { return group_ == 0 && offset_ == 0; }

    // The next data sub-field of a variable size X-PAD; no bytes when there is nothing to send.
    SubField next_subfield() {
        SubField out;
        if (groups_.empty()) {
            return out;
        }
        out.indicator = static_cast<std::uint8_t>((length_code(settings_.subfield_bytes) << 5) | (offset_ == 0 ? 2U : 3U));
        take(settings_.subfield_bytes, out.bytes);
        return out;
    }

    // The next PAD field with one sub-field: the X-PAD bytes in the order of transmission followed by the two F-PAD bytes.
    // Empty when there is nothing to send.
    std::vector<std::uint8_t> next_pad_field() {
        if (groups_.empty()) {
            return {};
        }
        if (settings_.xpad != XPad::Short) {
            return variable_pad_field({next_subfield()});
        }
        const bool start = offset_ == 0;  // a continuation in the next frame needs no contents indicator
        std::vector<std::uint8_t> field;
        if (start) {
            field.push_back(2);  // dynamic label: start of a data group
        }
        take(start ? 3 : 4, field);
        std::reverse(field.begin(), field.end());
        field.push_back(0x10);                     // F-PAD type 00, short X-PAD
        field.push_back(start ? 0x02 : 0x00);      // contents indicator flag
        return field;
    }

   private:
    static unsigned length_code(unsigned bytes) {
        constexpr unsigned sizes[] = {4, 6, 8, 12, 16, 24, 32, 48};
        return static_cast<unsigned>(std::find(std::begin(sizes), std::end(sizes), bytes) - std::begin(sizes));
    }

    // The next `room` bytes of the data group in hand, zeros after its end.
    void take(std::size_t room, std::vector<std::uint8_t>& out) {
        const std::vector<std::uint8_t>& group = groups_[group_];
        const std::size_t count = std::min(room, group.size() - offset_);
        const auto from = group.begin() + static_cast<std::ptrdiff_t>(offset_);
        out.insert(out.end(), from, from + static_cast<std::ptrdiff_t>(count));
        out.insert(out.end(), room - count, 0);
        offset_ += count;
        if (offset_ == group.size()) {
            offset_ = 0;
            group_ = (group_ + 1) % groups_.size();
        }
    }

    std::vector<std::vector<std::uint8_t>> label_groups() const {
        std::vector<std::vector<std::uint8_t>> groups;
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(label_.data());
        const std::size_t segments = (label_.size() + kDlsSegmentBytes - 1) / kDlsSegmentBytes;
        for (std::size_t i = 0; i < segments; ++i) {
            const std::size_t size = std::min(kDlsSegmentBytes, label_.size() - i * kDlsSegmentBytes);
            const unsigned flags = (label_toggle_ ? 0x80U : 0U) | (i == 0 ? 0x40U : 0U) | (i + 1 == segments ? 0x20U : 0U);
            const unsigned second = i == 0 ? static_cast<unsigned>(label_charset_) << 4 : static_cast<unsigned>(i) << 4;
            groups.push_back(data_group(static_cast<std::uint8_t>(flags | (size - 1)), static_cast<std::uint8_t>(second),
                                        bytes + i * kDlsSegmentBytes, size));
        }
        return groups;
    }

    // The toggle bit of a command: inverted when the command is not the last one sent.
    std::uint8_t next_command_toggle(std::vector<std::uint8_t> command) {
        if (command != command_) {
            command_toggle_ = !command_.empty() && !command_toggle_;
            command_ = std::move(command);
        }
        return command_toggle_ ? 0x80 : 0x00;
    }

    std::vector<std::uint8_t> tags_group(const Message& message) {
        const std::vector<Tag> dummy = {Tag{}};
        const std::vector<Tag>& tags = message.tags.empty() ? dummy : message.tags;
        std::vector<std::uint8_t> body = {static_cast<std::uint8_t>((message.item_toggle ? 0x08U : 0U) |
                                                                    (message.item_running ? 0x04U : 0U) | (tags.size() - 1))};
        for (const Tag& tag : tags) {
            body.push_back(static_cast<std::uint8_t>(tag.content_type));
            body.push_back(static_cast<std::uint8_t>(tag.start));
            body.push_back(static_cast<std::uint8_t>(tag.length));
        }
        const std::uint8_t link = label_toggle_ ? 0x80 : 0x00;
        std::vector<std::uint8_t> identity = {0x02, link};
        identity.insert(identity.end(), body.begin(), body.end());
        const std::uint8_t toggle = next_command_toggle(std::move(identity));
        // one and only segment, command flag, DL Plus command; then the link bit and the number of bytes minus 1
        return data_group(static_cast<std::uint8_t>(toggle | 0x70U | 0x02U), static_cast<std::uint8_t>(link | (body.size() - 1)),
                          body.data(), body.size());
    }

    void replace(std::vector<std::vector<std::uint8_t>> groups) {
        if (groups != groups_) {
            groups_ = std::move(groups);
            group_ = 0;
            offset_ = 0;
        }
    }

    PadSettings settings_;
    std::string label_;
    Charset label_charset_ = Charset::Utf8;
    bool has_label_ = false;
    bool sent_label_ = false;
    bool label_toggle_ = false;
    bool command_toggle_ = false;
    std::vector<std::uint8_t> command_;  // the last command sent, without its toggle bit
    std::vector<std::vector<std::uint8_t>> groups_;
    std::size_t group_ = 0;
    std::size_t offset_ = 0;
};

// Reads PAD settings and a label from a configuration text:
//   xpad (variable or short), subfield_bytes, subfields (1 to 4), charset (utf8 or ebu), dl_plus, text, item_toggle, item_running
//   tag = content_type start length   (repeatable, up to 4)
// '#' starts a comment line. On success both are stored; otherwise both are left unchanged.
inline std::string parse_pad(std::string_view source, PadSettings& settings, Message& message) {
    PadSettings s;
    Message m;
    for (const text::Line& line : text::lines_of(source)) {
        const std::string where = "line " + std::to_string(line.number) + ": ";
        std::string key;
        std::string_view value;
        if (!text::split_pair(line.content, key, value)) {
            return where + "expected key = value";
        }
        bool ok = true;
        unsigned long whole = 0;
        if (key == "xpad") {
            ok = value == "variable" || value == "short";
            s.xpad = value == "short" ? XPad::Short : XPad::Variable;
        } else if (key == "subfield_bytes") {
            ok = text::to_unsigned(value, 10, 48UL, whole);
            s.subfield_bytes = static_cast<unsigned>(whole);
        } else if (key == "subfields") {
            ok = text::to_unsigned(value, 10, 4UL, whole);
            s.subfields = static_cast<unsigned>(whole);
        } else if (key == "charset") {
            ok = value == "utf8" || value == "ebu";
            s.charset = value == "ebu" ? Charset::EbuLatin : Charset::Utf8;
        } else if (key == "dl_plus") {
            ok = text::to_bool(value, s.dl_plus);
        } else if (key == "item_toggle") {
            ok = text::to_bool(value, m.item_toggle);
        } else if (key == "item_running") {
            ok = text::to_bool(value, m.item_running);
        } else if (key == "text") {
            m.text = std::string(value);
        } else if (key == "tag") {
            unsigned long numbers[3] = {};
            std::string_view rest = value;
            for (unsigned long& number : numbers) {
                const std::size_t end = std::min(rest.find_first_of(" \t"), rest.size());
                ok = ok && text::to_unsigned(rest.substr(0, end), 10, 127UL, number);
                rest = text::trim(rest.substr(end));
            }
            ok = ok && rest.empty();
            m.tags.push_back({static_cast<unsigned>(numbers[0]), static_cast<unsigned>(numbers[1]), static_cast<unsigned>(numbers[2])});
        } else {
            return where + "unknown key " + key;
        }
        if (!ok) {
            return where + "bad value for " + key;
        }
    }
    Inserter check;
    std::string problem = check.configure(s);
    if (problem.empty()) {
        problem = check.set_message(m);
    }
    if (!problem.empty()) {
        return problem;
    }
    settings = s;
    message = m;
    return std::string();
}

}  // namespace synwave::encoder::pad
