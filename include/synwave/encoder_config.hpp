// =============================================================================
// SYNWAVE - include/synwave/encoder_config.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "synwave/audio_input.hpp"
#include "synwave/preemphasis.hpp"
#include "synwave/text_config.hpp"

namespace synwave::encoder {

// Settings of the encoder front end. The defaults are conservative: only the FM path is on (the first laboratory step is
// FM-only), pre-emphasis is 50 us, and only the usual sample rates are accepted. Every value can be set from a configuration
// text (see parse_encoder_config).
struct EncoderConfig {
    AudioFormat input;                    // what arrives from the media stage
    std::vector<std::uint32_t> allowed_sample_rates = {32000, 44100, 48000, 96000, 192000};
    std::uint32_t fm_audio_rate_hz = 192000;  // rate at which the FM path works (pre-emphasis, hand-over to the multiplexer)
    double preemphasis_us = 50.0;         // 0, 50 or 75
    double preemphasis_pole_us = 4.0;
    bool fm_enabled = true;
    bool dab_enabled = false;
};

// True when the input has to be resampled before the FM path.
inline bool needs_resampling(const EncoderConfig& config) { return config.input.sample_rate_hz != config.fm_audio_rate_hz; }

// An empty string when the configuration is usable, otherwise the first problem found.
inline std::string validate(const EncoderConfig& c) {
    const auto allowed = [&c](std::uint32_t rate) {
        return std::find(c.allowed_sample_rates.begin(), c.allowed_sample_rates.end(), rate) != c.allowed_sample_rates.end();
    };
    if (c.allowed_sample_rates.empty()) {
        return "allowed_sample_rates must not be empty";
    }
    for (const std::uint32_t rate : c.allowed_sample_rates) {
        if (rate < 8000 || rate > 384000) {
            return "allowed_sample_rates must be between 8000 and 384000";
        }
    }
    if (!allowed(c.input.sample_rate_hz)) {
        return "input_sample_rate_hz is not in allowed_sample_rates";
    }
    if (c.input.channels < 1 || c.input.channels > 2) {
        return "input_channels must be 1 or 2";
    }
    if (!c.fm_enabled && !c.dab_enabled) {
        return "at least one of fm_enabled and dab_enabled must be on";
    }
    if (c.fm_enabled) {
        if (!allowed(c.fm_audio_rate_hz)) {
            return "fm_audio_rate_hz is not in allowed_sample_rates";
        }
        if (c.preemphasis_us != 0.0 && c.preemphasis_us != 50.0 && c.preemphasis_us != 75.0) {
            return "preemphasis_us must be 0, 50 or 75";
        }
        if (c.preemphasis_us != 0.0 && c.fm_audio_rate_hz < kPreemphasisMinRateHz) {
            return "pre-emphasis needs fm_audio_rate_hz of 96000 or more";
        }
        if (!(c.preemphasis_pole_us >= 1.0 && c.preemphasis_pole_us <= 10.0)) {
            return "preemphasis_pole_us must be between 1 and 10";
        }
    }
    return std::string();
}

// Reads "key = value" lines ('#' starts a comment line) over the defaults. On success the result is stored in `config` and
// the returned string is empty; otherwise `config` is left unchanged and the string names the line and the problem.
// allowed_sample_rates is a comma-separated list.
inline std::string parse_encoder_config(std::string_view source, EncoderConfig& config) {
    EncoderConfig c;
    for (const text::Line& line : text::lines_of(source)) {
        const std::string where = "line " + std::to_string(line.number) + ": ";
        std::string key;
        std::string_view value;
        if (!text::split_pair(line.content, key, value)) {
            return where + "expected key = value";
        }
        bool ok = true;
        double number = 0.0;
        unsigned long whole = 0;
        if (key == "input_sample_rate_hz") {
            ok = text::to_unsigned(value, 10, 4000000UL, whole);
            c.input.sample_rate_hz = static_cast<std::uint32_t>(whole);
        } else if (key == "input_channels") {
            ok = text::to_unsigned(value, 10, 64UL, whole);
            c.input.channels = static_cast<unsigned>(whole);
        } else if (key == "input_format") {
            ok = parse_sample_format(value, c.input.format);
        } else if (key == "allowed_sample_rates") {
            c.allowed_sample_rates.clear();
            std::size_t start = 0;
            while (ok && start <= value.size()) {
                std::size_t end = value.find(',', start);
                if (end == std::string_view::npos) {
                    end = value.size();
                }
                ok = text::to_unsigned(text::trim(value.substr(start, end - start)), 10, 4000000UL, whole);
                c.allowed_sample_rates.push_back(static_cast<std::uint32_t>(whole));
                start = end + 1;
            }
        } else if (key == "fm_audio_rate_hz") {
            ok = text::to_unsigned(value, 10, 4000000UL, whole);
            c.fm_audio_rate_hz = static_cast<std::uint32_t>(whole);
        } else if (key == "preemphasis_us") {
            ok = text::to_double(value, number);
            c.preemphasis_us = number;
        } else if (key == "preemphasis_pole_us") {
            ok = text::to_double(value, number);
            c.preemphasis_pole_us = number;
        } else if (key == "fm_enabled") {
            ok = text::to_bool(value, c.fm_enabled);
        } else if (key == "dab_enabled") {
            ok = text::to_bool(value, c.dab_enabled);
        } else {
            return where + "unknown key " + key;
        }
        if (!ok) {
            return where + "bad value for " + key;
        }
    }
    const std::string problem = validate(c);
    if (!problem.empty()) {
        return problem;
    }
    config = c;
    return std::string();
}

}  // namespace synwave::encoder
