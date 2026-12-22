// =============================================================================
// SYNWAVE - include/synwave/dab_model.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "synwave/text_config.hpp"

namespace synwave::encoder::dab {

// Data model of a DAB+ ensemble: the ensemble, its services, the audio components of each service and the text sent with them
// (dynamic label). It holds and checks the data only; no audio is coded and no frame is made.

// Equal error protection, profile A, from the most protected (1-A) to the least (4-A).
enum class Protection { P1A = 1, P2A = 2, P3A = 3, P4A = 4 };

constexpr unsigned kCapacityUnits = 864;  // units of one common interleaved frame available to the sub-channels
constexpr unsigned kMaxSubchannelId = 63;
constexpr unsigned kMinBitrateKbps = 8;
constexpr unsigned kMaxBitrateKbps = 192;
constexpr std::size_t kLabelLength = 16;
constexpr std::size_t kShortLabelLength = 8;
constexpr std::size_t kDlsLength = 128;

struct Component {
    unsigned subchannel_id = 0;
    unsigned bitrate_kbps = 0;
    Protection protection = Protection::P3A;
    unsigned audio_sample_rate_hz = 48000;  // 32000 or 48000
    std::string dls;                        // dynamic label text
};

struct Service {
    std::uint16_t sid = 0;
    std::string label;
    std::string short_label;
    unsigned pty = 0;
    std::vector<Component> components;
};

struct Ensemble {
    std::uint16_t eid = 0;
    std::string label;
    std::string short_label;
    std::vector<Service> services;
};

// Size of a sub-channel in capacity units: the bit rate in steps of 8 kbit/s times 12, 8, 6 or 4 for protection 1-A to 4-A.
constexpr unsigned capacity_units(unsigned bitrate_kbps, Protection protection) {
    constexpr unsigned factor[4] = {12, 8, 6, 4};
    return (bitrate_kbps / 8) * factor[static_cast<unsigned>(protection) - 1];
}

// The characters of a short label are taken from the label, in the same order.
inline bool is_short_label_of(const std::string& label, const std::string& short_label) {
    std::size_t at = 0;
    for (const char c : short_label) {
        at = label.find(c, at);
        if (at == std::string::npos) {
            return false;
        }
        ++at;
    }
    return true;
}

namespace detail {

inline std::string check_label(const std::string& what, const std::string& label, const std::string& short_label) {
    if (label.empty() || label.size() > kLabelLength || !text::printable(label)) {
        return what + " label must be 1 to 16 printable ASCII characters";
    }
    if (short_label.size() > kShortLabelLength || !text::printable(short_label)) {
        return what + " short label must be at most 8 printable ASCII characters";
    }
    if (!is_short_label_of(label, short_label)) {
        return what + " short label must use characters of the label, in order";
    }
    return std::string();
}

}  // namespace detail

// An empty string when the ensemble can be made, otherwise the first problem found.
inline std::string validate(const Ensemble& ensemble) {
    if (ensemble.eid == 0) {
        return "ensemble id must not be 0";
    }
    std::string problem = detail::check_label("ensemble", ensemble.label, ensemble.short_label);
    if (!problem.empty()) {
        return problem;
    }
    if (ensemble.services.empty()) {
        return "the ensemble needs at least one service";
    }
    std::set<unsigned> service_ids;
    std::set<unsigned> subchannel_ids;
    unsigned units = 0;
    for (const Service& service : ensemble.services) {
        if (service.sid == 0 || !service_ids.insert(service.sid).second) {
            return "service ids must be non-zero and unique";
        }
        problem = detail::check_label("service", service.label, service.short_label);
        if (!problem.empty()) {
            return problem;
        }
        if (service.pty > 31) {
            return "service program type must be between 0 and 31";
        }
        if (service.components.empty()) {
            return "every service needs at least one component";
        }
        for (const Component& component : service.components) {
            if (component.subchannel_id > kMaxSubchannelId || !subchannel_ids.insert(component.subchannel_id).second) {
                return "sub-channel ids must be 0 to 63 and unique";
            }
            if (component.bitrate_kbps < kMinBitrateKbps || component.bitrate_kbps > kMaxBitrateKbps || component.bitrate_kbps % 8 != 0) {
                return "bit rate must be a multiple of 8 kbit/s from 8 to 192";
            }
            if (component.audio_sample_rate_hz != 32000 && component.audio_sample_rate_hz != 48000) {
                return "audio sample rate must be 32000 or 48000";
            }
            if (component.dls.size() > kDlsLength || !text::printable(component.dls)) {
                return "dynamic label must be at most 128 printable ASCII characters";
            }
            units += capacity_units(component.bitrate_kbps, component.protection);
        }
    }
    if (units > kCapacityUnits) {
        return "the sub-channels need " + std::to_string(units) + " capacity units, the ensemble has 864";
    }
    return std::string();
}

// Capacity units used by all the components of an ensemble.
inline unsigned used_capacity_units(const Ensemble& ensemble) {
    unsigned units = 0;
    for (const Service& service : ensemble.services) {
        for (const Component& component : service.components) {
            units += capacity_units(component.bitrate_kbps, component.protection);
        }
    }
    return units;
}

// Reads an ensemble from sections: [ensemble], then [service] and [component] (a component belongs to the last service).
//   [ensemble]  eid (hex), label, short_label
//   [service]   sid (hex), label, short_label, pty
//   [component] subchannel, bitrate_kbps, protection (1A to 4A), sample_rate_hz, dls
// '#' starts a comment line. On success the result is stored in `ensemble`; otherwise it is left unchanged.
inline std::string parse_ensemble(std::string_view source, Ensemble& ensemble) {
    Ensemble e;
    enum class Section { None, Ensemble, Service, Component } section = Section::None;
    for (const text::Line& line : text::lines_of(source)) {
        const std::string where = "line " + std::to_string(line.number) + ": ";
        if (line.content.front() == '[') {
            if (line.content == "[ensemble]") {
                section = Section::Ensemble;
            } else if (line.content == "[service]") {
                section = Section::Service;
                e.services.emplace_back();
            } else if (line.content == "[component]") {
                if (e.services.empty()) {
                    return where + "a [component] needs a [service] before it";
                }
                section = Section::Component;
                e.services.back().components.emplace_back();
            } else {
                return where + "unknown section " + std::string(line.content);
            }
            continue;
        }
        std::string key;
        std::string_view value;
        if (!text::split_pair(line.content, key, value)) {
            return where + "expected key = value";
        }
        unsigned long whole = 0;
        bool ok = true;
        if (section == Section::Ensemble) {
            if (key == "eid") {
                ok = text::to_unsigned(value, 16, 0xFFFFUL, whole);
                e.eid = static_cast<std::uint16_t>(whole);
            } else if (key == "label") {
                e.label = std::string(value);
            } else if (key == "short_label") {
                e.short_label = std::string(value);
            } else {
                return where + "unknown ensemble key " + key;
            }
        } else if (section == Section::Service) {
            Service& service = e.services.back();
            if (key == "sid") {
                ok = text::to_unsigned(value, 16, 0xFFFFUL, whole);
                service.sid = static_cast<std::uint16_t>(whole);
            } else if (key == "label") {
                service.label = std::string(value);
            } else if (key == "short_label") {
                service.short_label = std::string(value);
            } else if (key == "pty") {
                ok = text::to_unsigned(value, 10, 31UL, whole);
                service.pty = static_cast<unsigned>(whole);
            } else {
                return where + "unknown service key " + key;
            }
        } else if (section == Section::Component) {
            Component& component = e.services.back().components.back();
            if (key == "subchannel") {
                ok = text::to_unsigned(value, 10, 1000UL, whole);
                component.subchannel_id = static_cast<unsigned>(whole);
            } else if (key == "bitrate_kbps") {
                ok = text::to_unsigned(value, 10, 100000UL, whole);
                component.bitrate_kbps = static_cast<unsigned>(whole);
            } else if (key == "protection") {
                if (value == "1A") {
                    component.protection = Protection::P1A;
                } else if (value == "2A") {
                    component.protection = Protection::P2A;
                } else if (value == "3A") {
                    component.protection = Protection::P3A;
                } else if (value == "4A") {
                    component.protection = Protection::P4A;
                } else {
                    ok = false;
                }
            } else if (key == "sample_rate_hz") {
                ok = text::to_unsigned(value, 10, 1000000UL, whole);
                component.audio_sample_rate_hz = static_cast<unsigned>(whole);
            } else if (key == "dls") {
                component.dls = std::string(value);
            } else {
                return where + "unknown component key " + key;
            }
        } else {
            return where + "a key needs a section before it";
        }
        if (!ok) {
            return where + "bad value for " + key;
        }
    }
    const std::string problem = validate(e);
    if (!problem.empty()) {
        return problem;
    }
    ensemble = e;
    return std::string();
}

}  // namespace synwave::encoder::dab
