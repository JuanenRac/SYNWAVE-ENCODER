// =============================================================================
// SYNWAVE - include/synwave/codec.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "synwave/text_config.hpp"

namespace synwave::encoder {

// The pluggable codec interface. A codec turns frames of PCM into access units (AU), one AU per frame. SYNWAVE ships no real
// audio codec: a real one is a plug-in that the user supplies and that is not distributed with SYNWAVE (see docs/ARCHITECTURE.md).

// Settings handed to a codec when it is configured.
struct CodecConfig {
    std::uint32_t sample_rate_hz = 48000;  // of the PCM frames
    unsigned channels = 2;                 // 1 or 2
    std::uint32_t bitrate_kbps = 64;       // target rate of the access units, 8 to 384; a codec may refuse it
    std::uint32_t frame_samples = 960;     // samples per channel in one input frame (960 is the DAB+ frame length)
};

// One input frame: interleaved floats between -1 and +1, exactly frame_samples * channels values.
struct PcmFrame {
    std::vector<float> samples;
};

// One access unit: the bytes a codec produced for one frame.
struct AccessUnit {
    std::vector<std::uint8_t> bytes;
};

enum class CodecState { Unconfigured, Ready, Failed };

inline const char* to_string(CodecState state) {
    switch (state) {
        case CodecState::Unconfigured:
            return "unconfigured";
        case CodecState::Ready:
            return "ready";
        case CodecState::Failed:
            return "failed";
    }
    return "unknown";
}

// Common range checks that every codec starts from. An empty string when the settings are usable.
inline std::string validate(const CodecConfig& c) {
    if (c.sample_rate_hz < 8000 || c.sample_rate_hz > 192000) {
        return "codec_sample_rate_hz must be between 8000 and 192000";
    }
    if (c.channels < 1 || c.channels > 2) {
        return "codec_channels must be 1 or 2";
    }
    if (c.bitrate_kbps < 8 || c.bitrate_kbps > 384) {
        return "codec_bitrate_kbps must be between 8 and 384";
    }
    if (c.frame_samples < 64 || c.frame_samples > 4096) {
        return "codec_frame_samples must be between 64 and 4096";
    }
    return std::string();
}

// The abstract codec. Calls: configure (once, or again after reset), encode (per frame), flush (end of stream), reset.
// Every method that can fail returns an empty string on success and the problem otherwise; after a failed encode the state
// is Failed and only reset() brings the codec back to Unconfigured.
class Codec {
public:
    virtual ~Codec() = default;

    virtual std::string name() const = 0;
    // True for codecs that exist only for tests (they do not compress). The catalog refuses them unless told otherwise.
    virtual bool test_only() const = 0;
    virtual CodecState state() const = 0;
    virtual std::string configure(const CodecConfig& config) = 0;
    // Appends the access unit(s) for one frame to `out`. Fails (and appends nothing) on a wrong state or frame size.
    virtual std::string encode(const PcmFrame& frame, std::vector<AccessUnit>& out) = 0;
    // Appends what is still buffered. The test codec buffers nothing.
    virtual std::string flush(std::vector<AccessUnit>& out) = 0;
    virtual void reset() = 0;
};

// The test codec: it does not compress. Each access unit is the frame as 16-bit little-endian PCM (2 bytes per value), so the
// bitrate setting is ignored apart from its range check. It is for host tests and must not be used to transmit.
class NullTestCodec final : public Codec {
public:
    static constexpr const char* kName = "null-test";

    std::string name() const override { return kName; }
    bool test_only() const override { return true; }
    CodecState state() const override { return state_; }

    std::string configure(const CodecConfig& config) override {
        const std::string problem = validate(config);
        if (!problem.empty()) {
            state_ = CodecState::Failed;
            return problem;
        }
        config_ = config;
        state_ = CodecState::Ready;
        return std::string();
    }

    std::string encode(const PcmFrame& frame, std::vector<AccessUnit>& out) override {
        if (state_ != CodecState::Ready) {
            return std::string("codec is not ready (") + to_string(state_) + ")";
        }
        if (frame.samples.size() != static_cast<std::size_t>(config_.frame_samples) * config_.channels) {
            state_ = CodecState::Failed;
            return "frame has the wrong number of samples";
        }
        AccessUnit unit;
        unit.bytes.reserve(frame.samples.size() * 2);
        for (const float value : frame.samples) {
            if (!(value >= -1.0f && value <= 1.0f)) {  // also false for NaN
                state_ = CodecState::Failed;
                return "frame has a sample outside -1..+1 or not finite";
            }
            const int whole = static_cast<int>(value * 32767.0f + (value < 0.0f ? -0.5f : 0.5f));
            const std::uint16_t word = static_cast<std::uint16_t>(static_cast<std::int16_t>(whole));
            unit.bytes.push_back(static_cast<std::uint8_t>(word & 0xFF));
            unit.bytes.push_back(static_cast<std::uint8_t>(word >> 8));
        }
        out.push_back(std::move(unit));
        return std::string();
    }

    std::string flush(std::vector<AccessUnit>&) override {
        return state_ == CodecState::Ready ? std::string() : std::string("codec is not ready");
    }

    void reset() override { state_ = CodecState::Unconfigured; }

    // The inverse of encode, for round-trip tests. False when the bytes are not whole 16-bit values.
    static bool decode(const AccessUnit& unit, std::vector<float>& out) {
        out.clear();
        if (unit.bytes.size() % 2 != 0) {
            return false;
        }
        for (std::size_t i = 0; i < unit.bytes.size(); i += 2) {
            const std::uint16_t word = static_cast<std::uint16_t>(unit.bytes[i] | (unit.bytes[i + 1] << 8));
            out.push_back(static_cast<float>(static_cast<std::int16_t>(word)) / 32767.0f);
        }
        return true;
    }

private:
    CodecConfig config_;
    CodecState state_ = CodecState::Unconfigured;
};

// Which codec to use and with what settings, read from a configuration text (docs/examples/codec.conf).
struct CodecSelection {
    std::string codec = "none";       // "none" = no codec chosen: the catalog refuses to create one
    bool allow_test_codecs = false;   // the test codec is refused unless this is on
    CodecConfig config;
};

// Reads "key = value" lines over the defaults. On success the result is stored in `selection` and the returned string is
// empty; otherwise `selection` is left unchanged and the string names the line and the problem.
inline std::string parse_codec_selection(std::string_view source, CodecSelection& selection) {
    CodecSelection s;
    for (const text::Line& line : text::lines_of(source)) {
        const std::string where = "line " + std::to_string(line.number) + ": ";
        std::string key;
        std::string_view value;
        if (!text::split_pair(line.content, key, value)) {
            return where + "expected key = value";
        }
        bool ok = true;
        unsigned long whole = 0;
        if (key == "codec") {
            ok = !value.empty() && value.size() <= 32 && text::printable(value) && value.find(' ') == std::string_view::npos;
            s.codec = std::string(value);
        } else if (key == "allow_test_codecs") {
            ok = text::to_bool(value, s.allow_test_codecs);
        } else if (key == "codec_sample_rate_hz") {
            ok = text::to_unsigned(value, 10, 4000000UL, whole);
            s.config.sample_rate_hz = static_cast<std::uint32_t>(whole);
        } else if (key == "codec_channels") {
            ok = text::to_unsigned(value, 10, 64UL, whole);
            s.config.channels = static_cast<unsigned>(whole);
        } else if (key == "codec_bitrate_kbps") {
            ok = text::to_unsigned(value, 10, 100000UL, whole);
            s.config.bitrate_kbps = static_cast<std::uint32_t>(whole);
        } else if (key == "codec_frame_samples") {
            ok = text::to_unsigned(value, 10, 1000000UL, whole);
            s.config.frame_samples = static_cast<std::uint32_t>(whole);
        } else {
            return where + "unknown key " + key;
        }
        if (!ok) {
            return where + "bad value for " + key;
        }
    }
    const std::string problem = validate(s.config);
    if (!problem.empty()) {
        return problem;
    }
    selection = s;
    return std::string();
}

// The codecs that can be created by name. A plug-in registers a factory here; the test codec is registered by
// register_test_codec(). Creating a codec by name configures it, so the caller gets a Ready codec or a reason.
class CodecCatalog {
public:
    using Factory = std::function<std::unique_ptr<Codec>()>;

    // False for an empty name, an already known name or an empty factory.
    bool add(const std::string& name, Factory factory) {
        if (name.empty() || !factory) {
            return false;
        }
        return factories_.emplace(name, std::move(factory)).second;
    }
    bool register_test_codec() {
        return add(NullTestCodec::kName, [] { return std::make_unique<NullTestCodec>(); });
    }
    bool has(const std::string& name) const { return factories_.count(name) != 0; }
    std::size_t size() const { return factories_.size(); }

    // On success `codec` holds a configured codec and the returned string is empty.
    std::string create(const CodecSelection& selection, std::unique_ptr<Codec>& codec) const {
        codec.reset();
        if (selection.codec == "none") {
            return "no codec chosen (codec = none)";
        }
        const auto found = factories_.find(selection.codec);
        if (found == factories_.end()) {
            return "unknown codec " + selection.codec;
        }
        std::unique_ptr<Codec> made = found->second();
        if (!made) {
            return "the factory of " + selection.codec + " returned no codec";
        }
        if (made->test_only() && !selection.allow_test_codecs) {
            return "codec " + selection.codec + " is for tests only (allow_test_codecs is off)";
        }
        const std::string problem = made->configure(selection.config);
        if (!problem.empty()) {
            return problem;
        }
        codec = std::move(made);
        return std::string();
    }

private:
    std::map<std::string, Factory> factories_;
};

}  // namespace synwave::encoder
