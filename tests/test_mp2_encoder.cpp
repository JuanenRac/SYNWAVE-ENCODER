// =============================================================================
// SYNWAVE - tests/test_mp2_encoder.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The Layer II encoder, read back by a reader of the side information written in this test: the CRC of the header and the
// side information, the scale factor CRC of the frame that follows and the place of the programme associated data. What a
// decoder gives back is measured by tools/codec_quality.py.
#include <cstdint>
#include <vector>

#include "synwave/mp2_encoder.hpp"

#include "check.hpp"

using namespace synwave::encoder;

namespace {

struct Reader {
    const std::vector<std::uint8_t>& data;
    std::size_t at = 0;
    unsigned take(unsigned bits) {
        unsigned value = 0;
        for (unsigned i = 0; i < bits; ++i, ++at) {
            value = value << 1 | ((data[at / 8] >> (7 - at % 8)) & 1U);
        }
        return value;
    }
};

std::uint16_t crc16(const std::vector<bool>& bits) {
    unsigned crc = 0xFFFF;
    for (const bool bit : bits) {
        const bool top = (crc & 0x8000U) != 0;
        crc = (crc << 1) & 0xFFFFU;
        if (top != bit) {
            crc ^= 0x8005U;
        }
    }
    return static_cast<std::uint16_t>(crc);
}

std::uint8_t crc8(const std::vector<bool>& bits) {
    unsigned crc = 0;
    for (const bool bit : bits) {
        const bool top = (crc & 0x80U) != 0;
        crc = (crc << 1) & 0xFFU;
        if (top != bit) {
            crc ^= 0x1DU;
        }
    }
    return static_cast<std::uint8_t>(crc);
}

struct Side {
    std::size_t bits_used = 0;                       // of the whole audio data
    std::vector<std::vector<bool>> scale_bits;       // the three top bits of the scale factors of each CRC group
};

// Reads one frame; false when its CRC is wrong.
bool read(const std::vector<std::uint8_t>& frame, const mp2::Header& h, Side& out) {
    mp2::Header got;
    if (!mp2::parse_header(frame.data(), frame.size(), got).empty() || got.bitrate_kbps != h.bitrate_kbps) {
        return false;
    }
    const unsigned channels = h.mode == mp2::Mode::SingleChannel ? 1 : 2;
    const unsigned each = h.bitrate_kbps / channels;
    // In a joint stereo stream each frame says itself whether it is plain or intensity stereo, and from which subband.
    const unsigned frame_mode = frame[3] >> 6;
    const std::size_t bound = frame_mode == 1 ? 4 + 4 * ((frame[3] >> 4) & 3U) : 32;
    if (h.mode == mp2::Mode::JointStereo ? frame_mode > 1 : frame_mode != static_cast<unsigned>(h.mode)) {
        return false;
    }
    Reader r{frame, 32};
    const unsigned sent_crc = r.take(16);
    std::vector<bool> protected_bits;
    for (int i = 16; i < 32; ++i) {
        protected_bits.push_back(((frame[static_cast<std::size_t>(i) / 8] >> (7 - i % 8)) & 1) != 0);
    }
    std::array<std::array<unsigned, 32>, 2> steps{};
    std::array<std::array<unsigned, 32>, 2> scfsi{};
    const std::size_t start = r.at;
    for (std::size_t sb = 0; sb < 32; ++sb) {
        const mp2::detail::Quantisers q = mp2::detail::quantisers(h.sample_rate_hz, each, sb);
        for (unsigned c = 0; c < (sb < bound ? channels : 1U) && q.bits != 0; ++c) {
            const unsigned index = r.take(q.bits);
            if (index > q.steps.size()) {
                return false;
            }
            steps[c][sb] = index == 0 ? 0 : q.steps[index - 1];
        }
        if (sb >= bound) {
            steps[1][sb] = steps[0][sb];
        }
    }
    for (std::size_t sb = 0; sb < 32; ++sb) {
        for (unsigned c = 0; c < channels; ++c) {
            if (steps[c][sb] != 0) {
                scfsi[c][sb] = r.take(2);
            }
        }
    }
    for (std::size_t at = start; at < r.at; ++at) {
        protected_bits.push_back(((frame[at / 8] >> (7 - at % 8)) & 1) != 0);
    }
    if (crc16(protected_bits) != sent_crc) {
        return false;
    }
    const bool four = h.sample_rate_hz == 24000 || each >= 56;
    out.scale_bits.assign(four ? 4 : 2, {});
    for (std::size_t sb = 0; sb < 32; ++sb) {
        const std::size_t group = sb < 4 ? 0 : sb < 8 ? 1 : sb < 16 ? 2 : 3;
        for (unsigned c = 0; c < channels; ++c) {
            if (steps[c][sb] == 0) {
                continue;
            }
            const int count = scfsi[c][sb] == 0 ? 3 : scfsi[c][sb] == 2 ? 1 : 2;
            for (int i = 0; i < count; ++i) {
                const unsigned index = r.take(6);
                for (int bit = 5; bit >= 3; --bit) {
                    out.scale_bits[group].push_back(((index >> bit) & 1U) != 0);
                }
            }
        }
    }
    for (std::size_t sb = 0; sb < 32; ++sb) {
        for (unsigned c = 0; c < (sb < bound ? channels : 1U); ++c) {
            if (steps[c][sb] != 0) {
                r.at += mp2::detail::sample_bits(steps[c][sb]);
            }
        }
    }
    out.bits_used = r.at;
    return true;
}

std::uint32_t seed = 7;
float noise() {
    seed = seed * 1103515245U + 12345U;
    return static_cast<float>((seed >> 16) % 2001) / 2000.0F - 0.5F;
}

int test_frames(unsigned rate, unsigned bitrate, mp2::Mode mode) {
    const mp2::Header h{rate, bitrate, mode};
    mp2::Encoder encoder;
    CHECK(encoder.configure(h).empty());
    const unsigned channels = encoder.channels();
    CHECK(encoder.input_samples() == (rate == 48000 ? 1152U : 2304U));
    const std::vector<std::uint8_t> pad = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0x20, 0x02};
    std::vector<std::vector<std::uint8_t>> frames;
    std::vector<float> pcm(encoder.input_samples() * channels);
    for (int i = 0; i < 6; ++i) {
        for (float& v : pcm) {
            v = i == 3 ? 0.0F : noise();
        }
        std::vector<std::uint8_t> frame;
        CHECK(encoder.encode(pcm.data(), pad, frame).empty());
        CHECK(frame.size() == mp2::frame_bytes(h));
        frames.push_back(frame);
    }
    for (std::size_t i = 1; i + 1 < frames.size(); ++i) {
        Side now;
        Side next;
        CHECK(read(frames[i], h, now) && read(frames[i + 1], h, next));
        const std::vector<std::uint8_t>& f = frames[i];
        const std::size_t words = next.scale_bits.size();
        CHECK(f[f.size() - 2] == 0x20 && f[f.size() - 1] == 0x02);  // F-PAD
        for (std::size_t g = 0; g < words; ++g) {
            CHECK(f[f.size() - 3 - g] == crc8(next.scale_bits[g]));  // of the frame that follows, the last group first
        }
        const std::size_t xpad = f.size() - 2 - words - 10;
        for (std::size_t n = 0; n < 10; ++n) {
            CHECK(f[xpad + n] == n + 1);
        }
        CHECK(now.bits_used <= xpad * 8);  // the audio ends before the X-PAD
    }
    return 0;
}

int test_refusals() {
    mp2::Encoder encoder;
    std::vector<std::uint8_t> out;
    const std::vector<float> pcm(2304);
    CHECK(!encoder.encode(pcm.data(), {}, out).empty());
    CHECK(!encoder.configure({48000, 80, mp2::Mode::Stereo}).empty());
    CHECK(!encoder.configure({32000, 64, mp2::Mode::Stereo}).empty());
    CHECK(!encoder.configure({48000, 80, mp2::Mode::DualChannel}).empty());
    CHECK(encoder.configure({48000, 128, mp2::Mode::JointStereo}).empty());
    CHECK(encoder.configure({48000, 128, mp2::Mode::DualChannel}).empty());
    CHECK(encoder.configure({48000, 32, mp2::Mode::SingleChannel}).empty());
    CHECK(!encoder.encode(pcm.data(), std::vector<std::uint8_t>(95), out).empty());
    CHECK(encoder.encode(pcm.data(), {}, out).empty());
    CHECK(out.size() == 96 && out[94] == 0 && out[95] == 0);
    return 0;
}

// Quantised values are what table 7 and the class of the quantiser say.
int test_quantiser() {
    for (const unsigned steps : {3U, 5U, 7U, 9U, 15U, 65535U}) {
        CHECK(mp2::detail::quantise(-1.0, steps) == 0);
        CHECK(mp2::detail::quantise(0.999999, steps) == steps - 1);
        CHECK(mp2::detail::quantise(0.0, steps) == (steps - 1) / 2);
    }
    CHECK(mp2::detail::code_bits(3) == 5 && mp2::detail::code_bits(5) == 7 && mp2::detail::code_bits(9) == 10);
    CHECK(mp2::detail::code_bits(7) == 3 && mp2::detail::code_bits(65535) == 16);
    // the sum of the allocation fields of one channel that TS 103 466 gives for each table
    const auto sum = [](unsigned rate, unsigned each) {
        unsigned total = 0;
        for (std::size_t sb = 0; sb < 32; ++sb) {
            total += mp2::detail::quantisers(rate, each, sb).bits;
        }
        return total;
    };
    CHECK(sum(48000, 96) == 88 && sum(48000, 48) == 26 && sum(24000, 32) == 75);
    return 0;
}

}  // namespace

int main() {
    CHECK(test_quantiser() == 0);
    CHECK(test_refusals() == 0);
    for (const unsigned bitrate : {64U, 96U, 112U, 128U, 192U, 256U, 384U}) {
        CHECK(test_frames(48000, bitrate, mp2::Mode::Stereo) == 0);
    }
    for (const unsigned bitrate : {32U, 48U, 56U, 64U, 80U, 96U, 192U}) {
        CHECK(test_frames(48000, bitrate, mp2::Mode::SingleChannel) == 0);
    }
    for (const unsigned bitrate : {32U, 64U, 160U}) {
        CHECK(test_frames(24000, bitrate, mp2::Mode::Stereo) == 0);
        CHECK(test_frames(24000, bitrate, mp2::Mode::SingleChannel) == 0);
    }
    // Joint stereo: plain stereo frames where the bits are enough, intensity stereo from a bound where they are not. Dual
    // channel: two channels of their own.
    for (const unsigned bitrate : {64U, 96U, 128U, 192U}) {
        CHECK(test_frames(48000, bitrate, mp2::Mode::JointStereo) == 0);
        CHECK(test_frames(48000, bitrate, mp2::Mode::DualChannel) == 0);
    }
    CHECK(test_frames(24000, 64, mp2::Mode::JointStereo) == 0);
    return 0;
}
