// =============================================================================
// SYNWAVE - tests/test_dab_frames.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Opaque test access units through super frames, and the frame layer of DAB audio. Test data only, no audio.
#include <string>
#include <utility>
#include <vector>

#include "synwave/dab_mp2.hpp"
#include "synwave/dab_test_units.hpp"

#include "check.hpp"

using namespace synwave::encoder;

namespace {

using Bytes = std::vector<std::uint8_t>;

int test_access_units() {
    for (const bool sbr : {false, true}) {
        for (const unsigned bitrate : {8U, 72U, 192U}) {
            dabplus::AudioParams p;
            p.sbr = sbr;
            const std::vector<AccessUnit> units = dabplus::test_units(p, bitrate, 3);
            CHECK(units.size() == 3U * dabplus::access_units(p));
            CHECK(units[0].bytes[0] == 'S' && units[0].bytes != units[1].bytes);

            std::vector<AccessUnit> read;
            CHECK(dabplus::read_units(dabplus::write_units(units), read).empty() && read.size() == units.size());
            Bytes stream;
            CHECK(dabplus::pack_units(p, bitrate, read, stream).empty());
            CHECK(stream.size() == 3U * bitrate / 8 * 120);
            std::vector<AccessUnit> back;
            CHECK(dabplus::unpack_units(stream, bitrate, back).empty() && back.size() == units.size());
            for (std::size_t i = 0; i < units.size(); ++i) {
                CHECK(back[i].bytes == units[i].bytes);
            }
            stream[stream.size() / 2] ^= 0x10;
            CHECK(!dabplus::unpack_units(stream, bitrate, back).empty() && back.size() == units.size());
        }
    }
    // Refusals leave the output as it was.
    dabplus::AudioParams p;
    std::vector<AccessUnit> units = dabplus::test_units(p, 64, 2);
    Bytes stream = {1};
    units.pop_back();
    CHECK(!dabplus::pack_units(p, 64, units, stream).empty() && stream == Bytes{1});
    units = dabplus::test_units(p, 64, 2);
    units.back().bytes.pop_back();
    CHECK(!dabplus::pack_units(p, 64, units, stream).empty() && stream == Bytes{1});
    CHECK(!dabplus::unpack_units(Bytes(100, 0), 64, units).empty());
    CHECK(dabplus::test_units(p, 12, 1).empty());
    for (const Bytes& bad : {Bytes{0}, Bytes{0, 0}, Bytes{0, 2, 7}}) {
        CHECK(!dabplus::read_units(bad, units).empty() && !units.empty());
    }
    return 0;
}

int test_layer_two() {
    mp2::Header h;  // 48 kHz, 64 kbit/s, stereo
    Bytes frame;
    CHECK(mp2::test_frame(h, frame).empty());
    CHECK(frame.size() == 192 && frame[0] == 0xFF && frame[1] == 0xFC && frame[2] == 0x44 && frame[3] == 0x00);
    CHECK(frame[mp2::kTestMarkAt] == 'S');
    h.bitrate_kbps = 48;
    h.mode = mp2::Mode::SingleChannel;
    CHECK(mp2::test_frame(h, frame).empty());
    CHECK(frame.size() == 144 && frame[2] == 0x24 && frame[3] == 0xC0);
    h.sample_rate_hz = 24000;
    h.bitrate_kbps = 64;
    CHECK(mp2::test_frame(h, frame).empty());
    CHECK(frame.size() == 384 && frame[1] == 0xF4 && frame[2] == 0x84);

    // Every allowed combination reads back.
    for (const unsigned rate : {48000U, 24000U}) {
        for (unsigned kbps = 8; kbps <= 384; kbps += 8) {
            for (unsigned mode = 0; mode < 4; ++mode) {
                const mp2::Header sent{rate, kbps, static_cast<mp2::Mode>(mode)};
                Bytes bytes;
                if (!mp2::test_frame(sent, bytes).empty()) {
                    continue;
                }
                mp2::Header got;
                CHECK(mp2::parse_header(bytes.data(), bytes.size(), got).empty());
                CHECK(got.sample_rate_hz == rate && got.bitrate_kbps == kbps && got.mode == sent.mode);
                CHECK(bytes.size() == mp2::frame_bytes(sent));
            }
        }
    }
    CHECK(!mp2::validate({48000, 48, mp2::Mode::Stereo}).empty());
    CHECK(!mp2::validate({48000, 224, mp2::Mode::SingleChannel}).empty());
    CHECK(!mp2::validate({48000, 8, mp2::Mode::SingleChannel}).empty());
    CHECK(!mp2::validate({24000, 192, mp2::Mode::Stereo}).empty());
    CHECK(!mp2::validate({44100, 64, mp2::Mode::Stereo}).empty());

    // A stream: all frames alike and whole.
    CHECK(mp2::test_frame({48000, 64, mp2::Mode::Stereo}, frame).empty());
    Bytes stream = frame;
    stream.insert(stream.end(), frame.begin(), frame.end());
    std::size_t frames = 0;
    CHECK(mp2::check_stream(stream, 64, frames).empty() && frames == 2);
    CHECK(!mp2::check_stream(stream, 96, frames).empty());
    CHECK(!mp2::check_stream(Bytes(), 64, frames).empty());
    Bytes damaged = stream;
    damaged.pop_back();
    CHECK(!mp2::check_stream(damaged, 64, frames).empty() && frames == 2);
    // Layer III, no CRC, 44.1 kHz, padding, emphasis, free bit rate.
    const std::vector<std::pair<std::size_t, std::uint8_t>> changes = {{1, 0xFA}, {1, 0xFD}, {2, 0x40}, {2, 0x46}, {3, 0x01}, {2, 0x04}};
    for (const auto& [at, value] : changes) {
        damaged = stream;
        damaged[192 + at] = value;
        CHECK(!mp2::check_stream(damaged, 64, frames).empty());
    }
    return 0;
}

}  // namespace

int main() {
    const int result = test_access_units();
    return result != 0 ? result : test_layer_two();
}
