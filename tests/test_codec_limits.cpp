// =============================================================================
// SYNWAVE - tests/test_codec_limits.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Boundary and failure cases of the pluggable codec interface that the main codec test does not cover: exact range limits,
// the sample encoding at its edges, state handling after a failure, the settings text and the catalog with a plug-in that is
// not the test codec. The plug-in below is made up for these tests and does not code any audio.
#include "synwave/codec.hpp"
#include "synwave/codec_registry.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"

using namespace synwave::encoder;

namespace {

// A stand-in for a user-supplied codec: it is not a test codec, it refuses bit rates above 320 and it buffers two frames per
// access unit, so that flush() has something to return.
class FakePlugin final : public Codec {
public:
    explicit FakePlugin(std::string name) : name_(std::move(name)) {}

    std::string name() const override { return name_; }
    bool test_only() const override { return false; }
    CodecState state() const override { return state_; }

    std::string configure(const CodecConfig& config) override {
        const std::string problem = validate(config);
        if (!problem.empty()) {
            state_ = CodecState::Failed;
            return problem;
        }
        if (config.bitrate_kbps > 320) {
            state_ = CodecState::Failed;
            return "fake plug-in: bit rate above 320 kbit/s";
        }
        config_ = config;
        pending_ = 0;
        state_ = CodecState::Ready;
        return std::string();
    }

    std::string encode(const PcmFrame& frame, std::vector<AccessUnit>& out) override {
        if (state_ != CodecState::Ready) {
            return "not ready";
        }
        if (frame.samples.size() != static_cast<std::size_t>(config_.frame_samples) * config_.channels) {
            state_ = CodecState::Failed;
            return "wrong frame";
        }
        ++pending_;
        if (pending_ == 2) {
            pending_ = 0;
            AccessUnit unit;
            unit.bytes.push_back(2);
            out.push_back(unit);
        }
        return std::string();
    }

    std::string flush(std::vector<AccessUnit>& out) override {
        if (state_ != CodecState::Ready) {
            return "not ready";
        }
        if (pending_ > 0) {
            AccessUnit unit;
            unit.bytes.push_back(static_cast<std::uint8_t>(pending_));
            out.push_back(unit);
            pending_ = 0;
        }
        return std::string();
    }

    void reset() override {
        state_ = CodecState::Unconfigured;
        pending_ = 0;
    }

private:
    std::string name_;
    CodecConfig config_;
    CodecState state_ = CodecState::Unconfigured;
    unsigned pending_ = 0;
};

PcmFrame silence(const CodecConfig& c) {
    PcmFrame frame;
    frame.samples.assign(static_cast<std::size_t>(c.frame_samples) * c.channels, 0.0f);
    return frame;
}

CodecSelection parsed(const std::string& text) {
    CodecSelection s;
    if (!parse_codec_selection(text, s).empty()) {
        s.codec = "parse failed";
    }
    return s;
}

}  // namespace

int main() {
    // --- Range limits are exact ---
    CodecConfig c;
    CHECK(validate(c).empty());
    c.sample_rate_hz = 8000;
    CHECK(validate(c).empty());
    c.sample_rate_hz = 7999;
    CHECK(validate(c) == "codec_sample_rate_hz must be between 8000 and 192000");
    c.sample_rate_hz = 192000;
    CHECK(validate(c).empty());
    c.sample_rate_hz = 192001;
    CHECK(!validate(c).empty());
    c = CodecConfig();
    c.channels = 0;
    CHECK(validate(c) == "codec_channels must be 1 or 2");
    c.channels = 1;
    CHECK(validate(c).empty());
    c.channels = 2;
    CHECK(validate(c).empty());
    c.channels = 3;
    CHECK(!validate(c).empty());
    c = CodecConfig();
    c.bitrate_kbps = 8;
    CHECK(validate(c).empty());
    c.bitrate_kbps = 7;
    CHECK(validate(c) == "codec_bitrate_kbps must be between 8 and 384");
    c.bitrate_kbps = 384;
    CHECK(validate(c).empty());
    c.bitrate_kbps = 385;
    CHECK(!validate(c).empty());
    c = CodecConfig();
    c.frame_samples = 64;
    CHECK(validate(c).empty());
    c.frame_samples = 63;
    CHECK(validate(c) == "codec_frame_samples must be between 64 and 4096");
    c.frame_samples = 4096;
    CHECK(validate(c).empty());
    c.frame_samples = 4097;
    CHECK(!validate(c).empty());
    c = CodecConfig();
    c.sample_rate_hz = 0;  // the first problem found is the one reported
    c.channels = 9;
    CHECK(validate(c) == "codec_sample_rate_hz must be between 8000 and 192000");

    // --- Names of the states ---
    CHECK(std::string(to_string(CodecState::Unconfigured)) == "unconfigured");
    CHECK(std::string(to_string(CodecState::Ready)) == "ready");
    CHECK(std::string(to_string(CodecState::Failed)) == "failed");
    CHECK(std::string(to_string(static_cast<CodecState>(99))) == "unknown");

    // --- The test codec at the edges of its sample range ---
    CodecConfig mono;
    mono.channels = 1;
    mono.frame_samples = 64;
    NullTestCodec codec;
    CHECK(codec.configure(mono).empty());
    PcmFrame edges = silence(mono);
    edges.samples[0] = 1.0f;
    edges.samples[1] = -1.0f;
    edges.samples[2] = 0.0f;
    edges.samples[3] = -0.0f;
    edges.samples[4] = 1e-6f;
    edges.samples[5] = 0.5f;
    edges.samples[6] = -0.5f;
    std::vector<AccessUnit> out;
    CHECK(codec.encode(edges, out).empty() && out.size() == 1 && out[0].bytes.size() == 128);
    const std::vector<std::uint8_t>& b = out[0].bytes;
    CHECK(b[0] == 0xFF && b[1] == 0x7F);    // +1.0 is 32767
    CHECK(b[2] == 0x01 && b[3] == 0x80);    // -1.0 is -32767, not -32768
    CHECK(b[4] == 0x00 && b[5] == 0x00);    // zero
    CHECK(b[6] == 0x00 && b[7] == 0x00);    // negative zero
    CHECK(b[8] == 0x00 && b[9] == 0x00);    // far below one step
    CHECK(b[10] == 0x00 && b[11] == 0x40);  // +0.5 rounds to 16384
    CHECK(b[12] == 0x00 && b[13] == 0xC0);  // -0.5 rounds to -16384
    std::vector<float> back;
    CHECK(NullTestCodec::decode(out[0], back) && back.size() == 64);
    CHECK(back[0] == 1.0f && back[1] == -1.0f && back[2] == 0.0f);
    AccessUnit lowest;
    lowest.bytes = {0x00, 0x80};  // -32768, which the encoder never writes
    CHECK(NullTestCodec::decode(lowest, back) && back.size() == 1 && back[0] < -1.0f);
    AccessUnit empty_unit;
    CHECK(NullTestCodec::decode(empty_unit, back) && back.empty());

    // Samples just outside the range, and infinities, are refused and nothing is appended (earlier content is kept).
    for (const float bad : {std::nextafter(1.0f, 2.0f), std::nextafter(-1.0f, -2.0f), std::numeric_limits<float>::infinity(),
                            -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        NullTestCodec strict_codec;
        CHECK(strict_codec.configure(mono).empty());
        std::vector<AccessUnit> kept(1);
        PcmFrame frame = silence(mono);
        frame.samples[63] = bad;  // the last value: the earlier ones were fine and must not leak out
        CHECK(!strict_codec.encode(frame, kept).empty());
        CHECK(kept.size() == 1 && kept[0].bytes.empty());
        CHECK(strict_codec.state() == CodecState::Failed);
    }

    // Encoding appends, it never clears what the caller already holds.
    NullTestCodec appender;
    CHECK(appender.configure(mono).empty());
    std::vector<AccessUnit> two;
    CHECK(appender.encode(silence(mono), two).empty());
    CHECK(appender.encode(silence(mono), two).empty());
    CHECK(two.size() == 2 && two[0].bytes == two[1].bytes);

    // --- State handling ---
    NullTestCodec fresh;
    std::vector<AccessUnit> sink;
    CHECK(fresh.encode(PcmFrame{}, sink) == "codec is not ready (unconfigured)");
    CHECK(fresh.state() == CodecState::Unconfigured);  // a refused call in the wrong state does not change the state
    CHECK(fresh.flush(sink) == "codec is not ready" && sink.empty());
    fresh.reset();
    CHECK(fresh.state() == CodecState::Unconfigured);  // reset of an unconfigured codec is harmless
    CHECK(fresh.configure(mono).empty());
    CHECK(fresh.flush(sink).empty() && sink.empty());
    CHECK(fresh.configure(mono).empty() && fresh.state() == CodecState::Ready);  // a second configure while ready is accepted
    PcmFrame too_long = silence(mono);
    too_long.samples.push_back(0.0f);
    CHECK(fresh.encode(too_long, sink) == "frame has the wrong number of samples");
    CHECK(fresh.state() == CodecState::Failed);
    CHECK(fresh.encode(silence(mono), sink) == "codec is not ready (failed)");
    CHECK(fresh.flush(sink) == "codec is not ready" && sink.empty());
    fresh.reset();
    CodecConfig other = mono;
    other.frame_samples = 128;
    CHECK(fresh.configure(other).empty());
    CHECK(!fresh.encode(silence(mono), sink).empty());  // a frame of the old size no longer fits
    CHECK(sink.empty());
    NullTestCodec stereo_codec;
    CodecConfig stereo;
    stereo.frame_samples = 4096;
    CHECK(stereo_codec.configure(stereo).empty());
    CHECK(stereo_codec.encode(silence(stereo), sink).empty());
    CHECK(sink.size() == 1 && sink[0].bytes.size() == 4096U * 2U * 2U);
    // A configuration that fails leaves a ready codec failed, with the reason.
    NullTestCodec ruined;
    CHECK(ruined.configure(mono).empty());
    CodecConfig bad_rate = mono;
    bad_rate.sample_rate_hz = 1;
    CHECK(ruined.configure(bad_rate) == "codec_sample_rate_hz must be between 8000 and 192000");
    CHECK(ruined.state() == CodecState::Failed);

    // --- Settings text ---
    CodecSelection selection;
    CHECK(parse_codec_selection("codec = null-test\r\nallow_test_codecs = yes\r\n", selection).empty());  // Windows line ends
    CHECK(selection.codec == "null-test" && selection.allow_test_codecs);
    CHECK(parse_codec_selection("# comment\n\n  codec=aac", selection).empty());  // no spaces, no final newline
    CHECK(selection.codec == "aac" && !selection.allow_test_codecs);               // keys not named go back to the defaults
    CHECK(parse_codec_selection("codec = a\ncodec = b\n", selection).empty() && selection.codec == "b");  // the last one wins
    CHECK(parse_codec_selection("codec = " + std::string(32, 'x') + "\n", selection).empty());
    CHECK(!parse_codec_selection("codec = " + std::string(33, 'x') + "\n", selection).empty());
    for (const char* flag : {"true", "1", "on", "yes", "false", "0", "off", "no"}) {
        CHECK(parse_codec_selection(std::string("allow_test_codecs = ") + flag + "\n", selection).empty());
    }
    CodecSelection edges_ok = parsed(
        "codec_sample_rate_hz = 8000\ncodec_channels = 1\ncodec_bitrate_kbps = 8\ncodec_frame_samples = 64\n");
    CHECK(edges_ok.codec == "none" && edges_ok.config.sample_rate_hz == 8000 && edges_ok.config.channels == 1);
    CHECK(edges_ok.config.bitrate_kbps == 8 && edges_ok.config.frame_samples == 64);
    edges_ok = parsed(
        "codec_sample_rate_hz = 192000\ncodec_channels = 2\ncodec_bitrate_kbps = 384\ncodec_frame_samples = 4096\n");
    CHECK(edges_ok.codec == "none" && edges_ok.config.sample_rate_hz == 192000 && edges_ok.config.frame_samples == 4096);
    CHECK(parse_codec_selection("codec = a\nnonsense\n", selection) == "line 2: expected key = value");
    CHECK(parse_codec_selection("# one\nfoo = 1\n", selection) == "line 2: unknown key foo");
    CHECK(parse_codec_selection("Codec = x\n", selection) == "line 1: unknown key Codec");  // keys are case sensitive
    CHECK(parse_codec_selection("allow_test_codecs = TRUE\n", selection) == "line 1: bad value for allow_test_codecs");
    CHECK(parse_codec_selection("codec_channels = 65\n", selection) == "line 1: bad value for codec_channels");
    CHECK(parse_codec_selection("codec_channels = 3\n", selection) == "codec_channels must be 1 or 2");  // parses, then fails the range
    CHECK(parse_codec_selection("codec_sample_rate_hz = 4000001\n", selection) == "line 1: bad value for codec_sample_rate_hz");
    CHECK(parse_codec_selection("codec_sample_rate_hz = 7999\n", selection) == "codec_sample_rate_hz must be between 8000 and 192000");
    const CodecSelection kept = selection;
    const char* const bad_texts[] = {
        "codec =\n",           "codec = a b\n",           "codec = a\tb\n",       "codec = caf\xC3\xA9\n",
        "codec_channels =\n",  "codec_bitrate_kbps = 7\n", "codec_bitrate_kbps = 385\n", "codec_frame_samples = 63\n",
        "codec_frame_samples = 4097\n", "codec_frame_samples = 1000001\n", "codec_bitrate_kbps = 100001\n",
        "codec_bitrate_kbps = 64.5\n", "codec_bitrate_kbps = 0x40\n", "codec_bitrate_kbps = 64 # kbit/s\n",
        "codec_bitrate_kbps = -64\n", "codec = ok\ncodec_channels = 9\n",
    };
    for (const char* text : bad_texts) {
        CHECK(!parse_codec_selection(text, selection).empty());
        CHECK(selection.codec == kept.codec && selection.config.channels == kept.config.channels);  // all or nothing
        CHECK(selection.config.bitrate_kbps == kept.config.bitrate_kbps && selection.allow_test_codecs == kept.allow_test_codecs);
    }

    // --- Catalog with a plug-in ---
    int made_count = 0;
    CodecCatalog catalog;
    CHECK(catalog.add("fake", [&made_count] {
        ++made_count;
        return std::make_unique<FakePlugin>("fake");
    }));
    CHECK(!catalog.add("fake", [] { return std::make_unique<FakePlugin>("second"); }));  // the first registration stays
    CHECK(catalog.size() == 1 && catalog.has("fake") && !catalog.has("Fake"));
    std::unique_ptr<Codec> made;
    CodecSelection use;
    use.codec = "fake";  // a plug-in that is not a test codec needs no allow_test_codecs
    CHECK(catalog.create(use, made).empty());
    CHECK(made != nullptr && made->name() == "fake" && made->state() == CodecState::Ready && made_count == 1);
    CHECK(!made->test_only());
    // Used through the base class: two frames make one unit, the third is held until flush.
    const PcmFrame plug_frame = silence(use.config);
    std::vector<AccessUnit> units;
    CHECK(made->encode(plug_frame, units).empty() && units.empty());
    CHECK(made->encode(plug_frame, units).empty() && units.size() == 1 && units[0].bytes[0] == 2);
    CHECK(made->encode(plug_frame, units).empty() && units.size() == 1);
    CHECK(made->flush(units).empty() && units.size() == 2 && units[1].bytes[0] == 1);
    CHECK(made->flush(units).empty() && units.size() == 2);  // nothing is left, nothing is added
    made->reset();
    CHECK(made->state() == CodecState::Unconfigured && !made->flush(units).empty() && units.size() == 2);
    // Another create replaces the codec held by the caller; a failing one empties it.
    use.config.bitrate_kbps = 321;
    CHECK(catalog.create(use, made) == "fake plug-in: bit rate above 320 kbit/s");
    CHECK(made == nullptr);
    use.config.bitrate_kbps = 320;
    CHECK(catalog.create(use, made).empty() && made != nullptr);
    use.config.bitrate_kbps = 5;
    CHECK(catalog.create(use, made) == "codec_bitrate_kbps must be between 8 and 384");
    CHECK(made == nullptr);
    // Names.
    use = CodecSelection();
    CHECK(catalog.create(use, made) == "no codec chosen (codec = none)");
    CHECK(catalog.add("none", [] { return std::make_unique<FakePlugin>("none"); }));  // the name can be registered...
    CHECK(catalog.create(use, made) == "no codec chosen (codec = none)");           // ...but it still means "no codec"
    CHECK(made == nullptr);
    use.codec = "Fake";
    CHECK(catalog.create(use, made) == "unknown codec Fake");  // names are case sensitive
    const int before = made_count;
    use.codec = "nothing";
    CHECK(catalog.create(use, made) == "unknown codec nothing" && made_count == before);  // no factory runs for an unknown name
    CHECK(catalog.register_test_codec());
    CHECK(catalog.size() == 3);
    use.codec = "null-test";
    CHECK(catalog.create(use, made) == "codec null-test is for tests only (allow_test_codecs is off)");
    CHECK(made == nullptr);
    use.allow_test_codecs = true;
    CHECK(catalog.create(use, made).empty() && made != nullptr && made->test_only());
    CHECK(catalog.add("hollow", [] { return std::unique_ptr<Codec>(); }));
    use.codec = "hollow";
    CHECK(catalog.create(use, made) == "the factory of hollow returned no codec" && made == nullptr);

    // --- The plain name registry ---
    CodecRegistry registry;
    CHECK(registry.add("Aac") && registry.add("aac") && registry.size() == 2);  // names are case sensitive
    CHECK(registry.has("Aac") && registry.has("aac") && !registry.has("AAC") && !registry.has(""));
    CHECK(!registry.add("aac") && registry.size() == 2);
    return 0;
}
