// =============================================================================
// SYNWAVE - tests/test_codec.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/codec.hpp"

#include <cmath>
#include <limits>
#include <memory>

#include "check.hpp"

#ifndef SYNWAVE_ENCODER_EXAMPLE_CODEC
#error "SYNWAVE_ENCODER_EXAMPLE_CODEC must name docs/examples/codec.conf"
#endif

using namespace synwave::encoder;

namespace {
PcmFrame sine_frame(const CodecConfig& c) {
    PcmFrame frame;
    for (std::uint32_t n = 0; n < c.frame_samples; ++n) {
        const float v = 0.5f * static_cast<float>(std::sin(6.2831853 * 1000.0 * n / c.sample_rate_hz));
        for (unsigned ch = 0; ch < c.channels; ++ch) {
            frame.samples.push_back(v);
        }
    }
    return frame;
}
}  // namespace

int main() {
    // States and configuration.
    NullTestCodec codec;
    CHECK(codec.state() == CodecState::Unconfigured);
    CHECK(codec.test_only());
    CHECK(codec.name() == "null-test");
    std::vector<AccessUnit> out;
    CHECK(!codec.encode(PcmFrame{}, out).empty());  // not configured
    CHECK(out.empty());
    CodecConfig config;
    CHECK(codec.configure(config).empty());
    CHECK(codec.state() == CodecState::Ready);

    // Round trip: no compression, so the decoded frame matches within 16-bit resolution.
    const PcmFrame frame = sine_frame(config);
    CHECK(codec.encode(frame, out).empty());
    CHECK(out.size() == 1);
    CHECK(out[0].bytes.size() == frame.samples.size() * 2);
    std::vector<float> back;
    CHECK(NullTestCodec::decode(out[0], back));
    CHECK(back.size() == frame.samples.size());
    for (std::size_t i = 0; i < back.size(); ++i) {
        CHECK(std::fabs(back[i] - frame.samples[i]) < 1.0f / 32767.0f);
    }
    AccessUnit odd;
    odd.bytes = {1, 2, 3};
    CHECK(!NullTestCodec::decode(odd, back));
    CHECK(back.empty());

    // Determinism and flush.
    std::vector<AccessUnit> again;
    CHECK(codec.encode(frame, again).empty());
    CHECK(again[0].bytes == out[0].bytes);
    std::vector<AccessUnit> flushed;
    CHECK(codec.flush(flushed).empty());
    CHECK(flushed.empty());

    // A wrong frame size or a bad sample fails the codec and appends nothing; reset brings it back.
    std::vector<AccessUnit> none;
    PcmFrame shorter = frame;
    shorter.samples.pop_back();
    CHECK(!codec.encode(shorter, none).empty());
    CHECK(none.empty());
    CHECK(codec.state() == CodecState::Failed);
    CHECK(!codec.encode(frame, none).empty());
    codec.reset();
    CHECK(codec.state() == CodecState::Unconfigured);
    CHECK(codec.configure(config).empty());
    PcmFrame loud = frame;
    loud.samples[3] = 1.5f;
    CHECK(!codec.encode(loud, none).empty());
    codec.reset();
    CHECK(codec.configure(config).empty());
    PcmFrame nan = frame;
    nan.samples[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!codec.encode(nan, none).empty());
    CHECK(none.empty());

    // Configuration range checks.
    CodecConfig bad = config;
    bad.sample_rate_hz = 100;
    CHECK(!validate(bad).empty());
    bad = config;
    bad.channels = 3;
    CHECK(!validate(bad).empty());
    bad = config;
    bad.bitrate_kbps = 7;
    CHECK(!validate(bad).empty());
    bad = config;
    bad.frame_samples = 10;
    CHECK(!validate(bad).empty());
    NullTestCodec refusing;
    CHECK(!refusing.configure(bad).empty());
    CHECK(refusing.state() == CodecState::Failed);

    // Mono works the same.
    CodecConfig mono = config;
    mono.channels = 1;
    NullTestCodec mono_codec;
    CHECK(mono_codec.configure(mono).empty());
    std::vector<AccessUnit> mono_out;
    CHECK(mono_codec.encode(sine_frame(mono), mono_out).empty());
    CHECK(mono_out[0].bytes.size() == mono.frame_samples * 2);

    // Selection text.
    CodecSelection selection;
    CHECK(parse_codec_selection("", selection).empty());
    CHECK(selection.codec == "none");
    CHECK(!selection.allow_test_codecs);
    CHECK(parse_codec_selection(synwave::test::read_file(SYNWAVE_ENCODER_EXAMPLE_CODEC), selection).empty());
    CHECK(selection.codec == "none");
    CHECK(selection.config.frame_samples == 960);
    CHECK(parse_codec_selection("codec = null-test\nallow_test_codecs = on\ncodec_channels = 1\n", selection).empty());
    CHECK(selection.codec == "null-test");
    CHECK(selection.allow_test_codecs);
    CHECK(selection.config.channels == 1);
    const CodecSelection kept = selection;
    CHECK(!parse_codec_selection("codec_bitrate_kbps = 9999\n", selection).empty());
    CHECK(!parse_codec_selection("codec = a b\n", selection).empty());
    CHECK(!parse_codec_selection("nonsense\n", selection).empty());
    CHECK(!parse_codec_selection("unknown_key = 1\n", selection).empty());
    CHECK(!parse_codec_selection("codec_channels = -1\n", selection).empty());
    CHECK(!parse_codec_selection("codec_channels = 3\n", selection).empty());
    CHECK(!parse_codec_selection("allow_test_codecs = maybe\n", selection).empty());
    CHECK(selection.codec == kept.codec && selection.config.channels == kept.config.channels);

    // Catalog.
    CodecCatalog catalog;
    CHECK(catalog.size() == 0);
    std::unique_ptr<Codec> made;
    CHECK(!catalog.create(CodecSelection{}, made).empty());  // codec = none
    CHECK(!catalog.add("", [] { return std::make_unique<NullTestCodec>(); }));
    CHECK(!catalog.add("x", nullptr));
    CHECK(catalog.register_test_codec());
    CHECK(!catalog.register_test_codec());
    CHECK(catalog.has("null-test") && !catalog.has("aac"));
    CodecSelection use;
    use.codec = "null-test";
    CHECK(!catalog.create(use, made).empty());  // test codec refused by default
    CHECK(made == nullptr);
    use.allow_test_codecs = true;
    CHECK(catalog.create(use, made).empty());
    CHECK(made != nullptr && made->state() == CodecState::Ready);
    use.codec = "aac";
    CHECK(!catalog.create(use, made).empty());
    CHECK(made == nullptr);
    use.codec = "null-test";
    use.config.channels = 5;
    CHECK(!catalog.create(use, made).empty());
    CHECK(catalog.add("empty", [] { return std::unique_ptr<Codec>(); }));
    use.codec = "empty";
    use.config.channels = 2;
    CHECK(!catalog.create(use, made).empty());
    return 0;
}
