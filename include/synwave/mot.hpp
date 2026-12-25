// =============================================================================
// SYNWAVE - include/synwave/mot.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "synwave/dab_pad.hpp"

namespace synwave::encoder::pad {

// MOT slideshow in the X-PAD: a picture is one MOT object (ETSI EN 301 234) in header mode, carried in MSC data groups
// (ETSI EN 300 401, clause 5.3.3), each one announced by a data group length indicator and sent with the X-PAD application
// types 12 (start) and 13 (continuation). The header asks for the picture to be shown at once (ETSI TS 101 499). The
// multiplex has to signal the slideshow with FIG 0/13. Not tried with a receiver.

constexpr std::size_t kSlideMaxBytes = 51200;  // TS 101 499, simple profile
constexpr unsigned kMotStart = 12;
constexpr unsigned kMotContinuation = 13;
constexpr unsigned kLengthIndicator = 1;

// What a picture can carry besides its name (ETSI TS 101 499): the category it belongs to with its place in it, and links.
struct SlideInfo {
    unsigned category = 0;  // 1 to 255, with `slide`; 0 for none
    unsigned slide = 0;     // 1 to 255
    std::string category_title;
    std::string click_url;     // ClickThroughURL
    std::string location_url;  // AlternativeLocationURL
};

inline std::string validate(const SlideInfo& info) {
    if (info.category > 255 || info.slide > 255 || (info.category == 0) != (info.slide == 0)) {
        return "category and slide are 1 to 255 and go together";
    }
    if (info.category_title.size() > 128 || (!info.category_title.empty() && info.category == 0)) {
        return "a category title is at most 128 bytes and needs a category";
    }
    for (const std::string* url : {&info.click_url, &info.location_url}) {
        if (url->size() > 512 || std::any_of(url->begin(), url->end(), [](char c) { return c <= 0x20 || c >= 0x7F; })) {
            return "a link is at most 512 characters of ASCII without blanks";
        }
    }
    return std::string();
}

// One data group and the application types of its first and its later X-PAD sub-fields.
struct PadGroup {
    unsigned start = kMotStart;
    unsigned continuation = kMotContinuation;
    std::vector<std::uint8_t> bytes;
};

// 1 for JPEG, 3 for PNG (MOT content subtypes of an image), 0 for anything else.
inline unsigned image_subtype(const std::vector<std::uint8_t>& image) {
    if (image.size() >= 4 && image[0] == 0xFF && image[1] == 0xD8 && image[2] == 0xFF) {
        return 1;
    }
    if (image.size() >= 8 && image[0] == 0x89 && image[1] == 'P' && image[2] == 'N' && image[3] == 'G') {
        return 3;
    }
    return 0;
}

// Turns pictures into data groups. It keeps the continuity index of the header and of the body data groups.
class MotEncoder {
public:
    explicit MotEncoder(std::size_t segment_bytes = 512) : segment_(std::clamp<std::size_t>(segment_bytes, 16, 8000)) {}

    // The data groups of one picture, each preceded by its length indicator. `name` is the ContentName (1 to 100 bytes of
    // ASCII); a receiver takes two objects with the same transport id as the same object. Empty when the picture is not a
    // JPEG or PNG, is larger than kSlideMaxBytes or the name cannot be used.
    std::vector<PadGroup> encode(const std::vector<std::uint8_t>& image, const std::string& name, std::uint16_t transport_id,
                                 const SlideInfo& info = {}) {
        const unsigned subtype = image_subtype(image);
        if (subtype == 0 || image.size() > kSlideMaxBytes || name.empty() || name.size() > 100 || !validate(info).empty()) {
            return {};
        }
        std::vector<std::uint8_t> extension = {0x85, 0x00, 0x00, 0x00, 0x00};  // TriggerTime: now
        extension.push_back(0xCC);                                               // ContentName
        extension.push_back(static_cast<std::uint8_t>(name.size() + 1));
        extension.push_back(0x40);  // character set: ISO Latin 1
        extension.insert(extension.end(), name.begin(), name.end());
        // A parameter of variable length: 11 and the parameter id, then one or two bytes of length.
        const auto parameter = [&extension](std::uint8_t id, const std::string& value) {
            extension.push_back(static_cast<std::uint8_t>(0xC0U | id));
            if (value.size() > 127) {
                extension.push_back(static_cast<std::uint8_t>(0x80U | (value.size() >> 8)));
            }
            extension.push_back(static_cast<std::uint8_t>(value.size() & 0xFFU));
            extension.insert(extension.end(), value.begin(), value.end());
        };
        if (info.category != 0) {
            parameter(0x25, {static_cast<char>(info.category), static_cast<char>(info.slide)});
        }
        if (!info.category_title.empty()) {
            parameter(0x26, info.category_title);
        }
        if (!info.click_url.empty()) {
            parameter(0x27, info.click_url);
        }
        if (!info.location_url.empty()) {
            parameter(0x28, info.location_url);
        }
        const std::uint32_t body = static_cast<std::uint32_t>(image.size());
        const std::uint32_t header = static_cast<std::uint32_t>(7 + extension.size());
        // Header core: BodySize(28) HeaderSize(13) ContentType(6, image) ContentSubType(9).
        const std::uint64_t core = (static_cast<std::uint64_t>(body) << 28) | (static_cast<std::uint64_t>(header) << 15) |
                                   (static_cast<std::uint64_t>(2U) << 9) | subtype;
        std::vector<std::uint8_t> head;
        for (int shift = 48; shift >= 0; shift -= 8) {
            head.push_back(static_cast<std::uint8_t>(core >> shift));
        }
        head.insert(head.end(), extension.begin(), extension.end());

        std::vector<PadGroup> out;
        add(out, 3, header_count_, transport_id, head);
        add(out, 4, body_count_, transport_id, image);
        return out;
    }

private:
    void add(std::vector<PadGroup>& out, unsigned type, unsigned& continuity, std::uint16_t transport_id,
             const std::vector<std::uint8_t>& data) const {
        const std::size_t segments = (data.size() + segment_ - 1) / segment_;
        for (std::size_t i = 0; i < segments; ++i) {
            const std::size_t size = std::min(segment_, data.size() - i * segment_);
            const bool last = i + 1 == segments;
            // header: CRC, segment and user access flags, type; continuity and repetition index
            std::vector<std::uint8_t> group = {static_cast<std::uint8_t>(0x70U | type),
                                               static_cast<std::uint8_t>((continuity & 0x0FU) << 4)};
            continuity = (continuity + 1) & 0x0FU;
            group.push_back(static_cast<std::uint8_t>((last ? 0x80U : 0U) | (i >> 8)));
            group.push_back(static_cast<std::uint8_t>(i & 0xFFU));
            group.push_back(0x12);  // user access field: transport id present, 2 bytes
            group.push_back(static_cast<std::uint8_t>(transport_id >> 8));
            group.push_back(static_cast<std::uint8_t>(transport_id & 0xFF));
            group.push_back(static_cast<std::uint8_t>(size >> 8));  // segmentation header: repetition 0 and size
            group.push_back(static_cast<std::uint8_t>(size & 0xFF));
            const auto from = data.begin() + static_cast<std::ptrdiff_t>(i * segment_);
            group.insert(group.end(), from, from + static_cast<std::ptrdiff_t>(size));
            const std::uint16_t crc = dabplus::au_crc(group.data(), group.size());
            group.push_back(static_cast<std::uint8_t>(crc >> 8));
            group.push_back(static_cast<std::uint8_t>(crc & 0xFF));

            std::vector<std::uint8_t> length = {static_cast<std::uint8_t>(group.size() >> 8),
                                                static_cast<std::uint8_t>(group.size() & 0xFF)};
            const std::uint16_t length_crc = dabplus::au_crc(length.data(), length.size());
            length.push_back(static_cast<std::uint8_t>(length_crc >> 8));
            length.push_back(static_cast<std::uint8_t>(length_crc & 0xFF));
            out.push_back({kLengthIndicator, kLengthIndicator, std::move(length)});
            out.push_back({kMotStart, kMotContinuation, std::move(group)});
        }
    }

    std::size_t segment_;
    unsigned header_count_ = 0;
    unsigned body_count_ = 0;
};

// The PAD of a service: the dynamic label (an Inserter) and the data groups of the slideshow share the X-PAD. A whole label
// goes out between two data groups. The slideshow needs variable size X-PAD.
class PadSchedule {
public:
    std::string configure(const PadSettings& settings) {
        std::string problem = label_.configure(settings);
        if (problem.empty()) {
            settings_ = settings;
            groups_.clear();
            offset_ = 0;
            in_label_ = true;
        }
        return problem;
    }

    Inserter& label() { return label_; }

    // Queues the data groups of a picture. False when the X-PAD is short.
    bool queue(const std::vector<PadGroup>& groups) {
        if (settings_.xpad != XPad::Variable) {
            return false;
        }
        groups_.insert(groups_.end(), groups.begin(), groups.end());
        return true;
    }

    std::size_t pending_groups() const { return groups_.size(); }

    // The next PAD field, empty when there is nothing to send. `limit` caps the number of sub-fields below that of the
    // settings, for a frame or access unit that has less room.
    std::vector<std::uint8_t> next_pad_field(unsigned limit = kMaxSubfields) {
        const unsigned count = settings_.xpad == XPad::Short ? 1U : std::min(settings_.subfields, limit);
        if (count == 0) {
            return {};
        }
        if (settings_.xpad == XPad::Short) {
            return label_.next_pad_field();  // short X-PAD carries the label only
        }
        std::vector<SubField> subfields;
        for (unsigned i = 0; i < count; ++i) {
            SubField subfield = next_subfield();
            if (subfield.bytes.empty()) {
                break;
            }
            subfields.push_back(std::move(subfield));
            if (groups_.empty() && label_.at_cycle_start()) {
                break;  // the label went whole and no picture waits: it is not repeated within one field
            }
        }
        return variable_pad_field(subfields);
    }

private:
    // The label while its turn lasts, else the data groups of the slideshow.
    SubField next_subfield() {
        if (in_label_ || groups_.empty()) {
            SubField subfield = label_.next_subfield();
            if (!subfield.bytes.empty()) {
                in_label_ = !label_.at_cycle_start() || groups_.empty();
                return subfield;
            }
            if (groups_.empty()) {
                return subfield;
            }
            in_label_ = false;
        }
        const PadGroup& group = groups_.front();
        const bool indicator = group.start == kLengthIndicator;
        constexpr unsigned sizes[] = {4, 6, 8, 12, 16, 24, 32, 48};
        const unsigned room = indicator ? 4 : settings_.subfield_bytes;
        const unsigned code = static_cast<unsigned>(std::find(std::begin(sizes), std::end(sizes), room) - std::begin(sizes));
        SubField out;
        out.indicator = static_cast<std::uint8_t>((code << 5) | (offset_ == 0 ? group.start : group.continuation));
        const std::size_t take = std::min<std::size_t>(room, group.bytes.size() - offset_);
        const auto from = group.bytes.begin() + static_cast<std::ptrdiff_t>(offset_);
        out.bytes.assign(from, from + static_cast<std::ptrdiff_t>(take));
        out.bytes.resize(room, 0);
        offset_ += take;
        if (offset_ == group.bytes.size()) {
            offset_ = 0;
            groups_.pop_front();
            in_label_ = !indicator;  // the length indicator stays with its data group
        }
        return out;
    }

    PadSettings settings_;
    Inserter label_;
    std::deque<PadGroup> groups_;
    std::size_t offset_ = 0;
    bool in_label_ = true;
};

}  // namespace synwave::encoder::pad
