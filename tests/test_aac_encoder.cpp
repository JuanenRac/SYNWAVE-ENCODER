// =============================================================================
// SYNWAVE - tests/test_aac_encoder.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Sizes, limits and behaviour of the AAC LC encoder. That its output decodes to the input is checked with independent
// decoders by tools/codec_quality.py, which only runs in CI.
#include "synwave/aac_encoder.hpp"

#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "check.hpp"

using namespace synwave::encoder;

namespace {

std::vector<float> signal(std::size_t frames, unsigned channels, unsigned seed) {
    std::vector<float> out(frames * channels);
    unsigned state = seed;
    for (std::size_t n = 0; n < frames; ++n) {
        for (unsigned c = 0; c < channels; ++c) {
            state = state * 1103515245U + 12345U;
            const float noise = static_cast<float>((state >> 16) % 2001) / 1000.0F - 1.0F;
            const float tone = std::sin(0.05F * static_cast<float>(n * (c + 1)));
            const bool burst = (n / 4096) % 3 == 1;
            out[n * channels + c] = 0.4F * tone + (burst ? 0.55F * noise : 0.01F * noise);
        }
    }
    return out;
}

template <std::size_t N>
bool complete(const std::array<aac::tables::Code, N>& book) {
    double sum = 0.0;
    for (const auto& code : book) {
        sum += std::pow(2.0, -static_cast<double>(code.length));
    }
    for (std::size_t i = 0; i < N; ++i) {
        for (std::size_t j = 0; j < N; ++j) {
            if (i != j && book[i].length <= book[j].length && (book[j].bits >> (book[j].length - book[i].length)) == book[i].bits) {
                return false;
            }
        }
    }
    return sum == 1.0;
}

}  // namespace

int main() {
    namespace t = aac::tables;
    CHECK(complete(t::kScaleFactor));
    CHECK(complete(t::kBook1) && complete(t::kBook2) && complete(t::kBook3) && complete(t::kBook4) && complete(t::kBook5));
    CHECK(complete(t::kBook6) && complete(t::kBook7) && complete(t::kBook8) && complete(t::kBook9) && complete(t::kBook10));
    CHECK(complete(t::kBook11));
    CHECK(aac::kLongBands.back() == 960 && aac::kShortBands.back() == 120);

    // Every bit rate and layout gives super frames that pass the reader, or a clear refusal.
    for (const unsigned rate : {48000U, 32000U}) {
        for (const bool stereo : {false, true}) {
            for (unsigned bitrate = 8; bitrate <= 192; bitrate += 8) {
                aac::SuperFrameEncoder encoder;
                const std::string problem = encoder.configure(rate, stereo, bitrate);
                if (!problem.empty()) {
                    CHECK(bitrate < 24);
                    continue;
                }
                const std::vector<float> pcm = signal(encoder.samples() * 3, stereo ? 2 : 1, bitrate);
                for (std::size_t k = 0; k < 3; ++k) {
                    std::vector<std::uint8_t> frame;
                    CHECK(encoder.encode(pcm.data() + k * encoder.samples() * (stereo ? 2 : 1), {}, frame).empty());
                    CHECK(frame.size() == 120U * (bitrate / 8));
                    dabplus::SuperFrame read;
                    CHECK(dabplus::read_super_frame(frame, bitrate, read).empty());
                    const bool sbr = bitrate <= dabplus::kSbrAlwaysKbps;  // the rule of low bit rates
                    CHECK(read.params.sbr == sbr && !read.params.ps);
                    CHECK(read.params.stereo == stereo && read.params.dac_48k == (rate == 48000));
                    CHECK(read.aus.size() == (sbr ? (rate == 48000 ? 3U : 2U) : rate == 48000 ? 6U : 4U));
                }
            }
        }
    }

    // PAD data goes in front of each access unit, unchanged.
    aac::SuperFrameEncoder encoder;
    CHECK(encoder.configure(48000, true, 96).empty());
    const std::vector<std::uint8_t> pad = {0x80, 0x03, 0x11, 0x22, 0x33};
    const std::vector<float> pcm = signal(encoder.samples(), 2, 7);
    std::vector<std::uint8_t> frame;
    CHECK(encoder.encode(pcm.data(), std::vector<std::vector<std::uint8_t>>(6, pad), frame).empty());
    dabplus::SuperFrame read;
    CHECK(dabplus::read_super_frame(frame, 96, read).empty());
    for (const AccessUnit& au : read.aus) {
        CHECK(std::equal(pad.begin(), pad.end(), au.bytes.begin()));
    }
    // Too much PAD: nothing is written.
    std::vector<std::uint8_t> untouched = {1};
    CHECK(!encoder.encode(pcm.data(), std::vector<std::vector<std::uint8_t>>(6, std::vector<std::uint8_t>(400, 0)), untouched).empty());
    CHECK(untouched.size() == 1);

    // Samples that are not finite or out of range do no harm.
    std::vector<float> bad(encoder.samples() * 2, std::numeric_limits<float>::quiet_NaN());
    bad[1] = std::numeric_limits<float>::infinity();
    bad[2] = 40.0F;
    CHECK(encoder.encode(bad.data(), {}, frame).empty());

    // Both psychoacoustic models give super frames that pass the reader; they are not the same frames.
    {
        std::array<std::vector<std::uint8_t>, 2> coded;
        for (const bool improved : {false, true}) {
            aac::SuperFrameEncoder model;
            CHECK(model.configure(48000, true, 96, false, false, true, improved).empty());
            const std::vector<float> in = signal(model.samples(), 2, 7);
            CHECK(model.encode(in.data(), {}, coded[improved ? 1 : 0]).empty());
            dabplus::SuperFrame read;
            CHECK(dabplus::read_super_frame(coded[improved ? 1 : 0], 96, read).empty());
        }
        CHECK(coded[0] != coded[1]);
    }

    CHECK(!aac::validate(aac::Settings{44100, 2, 128}).empty());
    CHECK(!aac::validate(aac::Settings{48000, 3, 128}).empty());

    // Behind the codec interface: access units of a constant size, two more on flush.
    CodecCatalog catalog;
    CHECK(catalog.add(aac::AacLcCodec::kName, [] { return std::make_unique<aac::AacLcCodec>(); }));
    CodecSelection selection;
    selection.codec = aac::AacLcCodec::kName;
    selection.config.bitrate_kbps = 128;
    std::unique_ptr<Codec> codec;
    CHECK(catalog.create(selection, codec).empty());
    std::vector<AccessUnit> units;
    CHECK(codec->encode(PcmFrame{signal(960, 2, 3)}, units).empty());
    CHECK(codec->flush(units).empty());
    CHECK(units.size() == 3 && units[0].bytes.size() == 320 && units[2].bytes.size() == 320);
    CHECK(!codec->encode(PcmFrame{std::vector<float>(10, 0.0F)}, units).empty());
    CHECK(codec->state() == CodecState::Failed);
    codec->reset();
    CHECK(codec->state() == CodecState::Unconfigured);
    return 0;
}
