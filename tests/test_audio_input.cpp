// =============================================================================
// SYNWAVE - tests/test_audio_input.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/audio_input.hpp"
#include "synwave/rate_convert.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

#include "check.hpp"

namespace {

std::vector<float> tone(double hz, unsigned rate, std::size_t frames) {
    std::vector<float> out(frames);
    for (std::size_t n = 0; n < frames; ++n) {
        out[n] = static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979323846 * hz * static_cast<double>(n) / rate));
    }
    return out;
}

// Power of the difference between `got` and `wanted`, and of `got` itself, away from the two ends.
double middle_power(const std::vector<float>& got, const std::vector<float>& wanted) {
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t n = 200; n + 200 < got.size(); ++n, ++count) {
        const double d = static_cast<double>(got[n]) - (wanted.empty() ? 0.0 : wanted[n]);
        sum += d * d;
    }
    return sum / static_cast<double>(count);
}

// Rate conversion: in time, clean, and nothing folded back.
int test_convert_rate() {
    using synwave::encoder::convert_rate;
    for (const unsigned rate : {8000U, 22050U, 32000U, 44100U, 96000U, 192000U}) {
        const std::vector<float> got = convert_rate(tone(1000.0, rate, rate / 2), 1, rate);
        CHECK(got.size() == 24000);
        CHECK(middle_power(got, tone(1000.0, 48000, 24000)) < 0.125 * 1e-5);  // 50 dB under the tone
    }
    // 30 kHz cannot be carried at 48 kHz.
    CHECK(middle_power(convert_rate(tone(30000.0, 96000, 48000), 1, 96000), {}) < 0.125 * 1e-5);
    CHECK(convert_rate(tone(1000.0, 48000, 100), 1, 48000) == tone(1000.0, 48000, 100));
    CHECK(convert_rate(tone(1000.0, 48000, 100), 1, 4000).empty());
    CHECK(convert_rate(tone(1000.0, 48000, 100), 0, 44100).empty());
    CHECK(convert_rate({}, 2, 44100).empty());
    return 0;
}

}  // namespace

int main() {
    if (test_convert_rate() != 0) {
        return 1;
    }
    using synwave::encoder::AudioFormat;
    using synwave::encoder::SampleFormat;
    using synwave::encoder::decode_audio;

    // Byte sizes.
    CHECK(synwave::encoder::bytes_per_sample(SampleFormat::S16) == 2);
    CHECK(synwave::encoder::bytes_per_sample(SampleFormat::S24) == 3);
    CHECK(synwave::encoder::bytes_per_sample(SampleFormat::F32) == 4);
    AudioFormat stereo16;
    CHECK(synwave::encoder::frame_bytes(stereo16) == 4);
    CHECK(stereo16.sample_rate_hz == 48000);

    // Names.
    SampleFormat parsed = SampleFormat::F32;
    CHECK(synwave::encoder::parse_sample_format("s24", parsed) && parsed == SampleFormat::S24);
    CHECK(!synwave::encoder::parse_sample_format("s32", parsed));

    std::vector<float> out;

    // 16-bit: -1, nearly +1, 0, half scale.
    const std::vector<std::uint8_t> s16 = {0x00, 0x80, 0xFF, 0x7F, 0x00, 0x00, 0x00, 0x40};
    CHECK(decode_audio(stereo16, s16.data(), s16.size(), out));
    CHECK(out.size() == 4);
    CHECK(out[0] == -1.0F);
    CHECK(std::abs(out[1] - 32767.0F / 32768.0F) < 1e-7F);
    CHECK(out[2] == 0.0F);
    CHECK(out[3] == 0.5F);

    // 24-bit.
    AudioFormat mono24;
    mono24.channels = 1;
    mono24.format = SampleFormat::S24;
    const std::vector<std::uint8_t> s24 = {0x00, 0x00, 0x80, 0xFF, 0xFF, 0x7F, 0x00, 0x00, 0x40};
    CHECK(decode_audio(mono24, s24.data(), s24.size(), out));
    CHECK(out.size() == 3);
    CHECK(out[0] == -1.0F);
    CHECK(out[1] > 0.99999F && out[1] < 1.0F);
    CHECK(out[2] == 0.5F);

    // 32-bit float: 0.5, -0.25, and 2.0 clipped to full scale. 0.5f = 0x3F000000, -0.25f = 0xBE800000, 2.0f = 0x40000000.
    AudioFormat float_stereo;
    float_stereo.format = SampleFormat::F32;
    const std::vector<std::uint8_t> f32 = {0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x80, 0xBE, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00};
    CHECK(decode_audio(float_stereo, f32.data(), f32.size(), out));
    CHECK(out.size() == 4);
    CHECK(out[0] == 0.5F);
    CHECK(out[1] == -0.25F);
    CHECK(out[2] == 1.0F);
    CHECK(out[3] == 0.0F);

    // Not a number or infinity: refused, nothing returned. NaN = 0x7FC00000.
    const std::vector<std::uint8_t> nan = {0x00, 0x00, 0xC0, 0x7F, 0x00, 0x00, 0x00, 0x00};
    CHECK(!decode_audio(float_stereo, nan.data(), nan.size(), out));
    CHECK(out.empty());

    // A partial frame, a bad channel count and no data.
    CHECK(!decode_audio(stereo16, s16.data(), 6, out));
    AudioFormat three = stereo16;
    three.channels = 3;
    CHECK(decode_audio(three, s16.data(), 6, out));
    AudioFormat nine = three;
    nine.channels = 9;
    CHECK(!decode_audio(nine, s16.data(), 0, out));
    // Down-mix: centre to both sides, the low frequency channel left out, nothing clips.
    const std::vector<float> centre = synwave::encoder::downmix_to_stereo({0.0F, 0.0F, 1.0F, 1.0F, 0.0F, 0.0F}, 6);
    CHECK(centre.size() == 2 && centre[0] == centre[1] && centre[0] > 0.28F && centre[0] < 0.30F);
    const std::vector<float> full = synwave::encoder::downmix_to_stereo(std::vector<float>(8, 1.0F), 8);
    CHECK(full.size() == 2 && full[0] <= 1.0001F && full[1] <= 1.0001F);
    const std::vector<float> side = synwave::encoder::downmix_to_stereo({1.0F, 0.0F, 0.0F, 0.0F}, 4);
    CHECK(side[0] > 0.5F && side[1] == 0.0F);
    three.channels = 0;
    CHECK(!decode_audio(three, s16.data(), 8, out));
    CHECK(decode_audio(stereo16, nullptr, 0, out));
    CHECK(out.empty());

    // Channels: stereo is split, mono goes to both sides.
    std::vector<float> left;
    std::vector<float> right;
    synwave::encoder::split_stereo({0.1F, 0.2F, 0.3F, 0.4F}, 2, left, right);
    CHECK(left.size() == 2 && right.size() == 2);
    CHECK(left[1] == 0.3F && right[0] == 0.2F);
    synwave::encoder::split_stereo({0.1F, 0.2F, 0.3F}, 1, left, right);
    CHECK(left == right && left.size() == 3);
    return 0;
}
