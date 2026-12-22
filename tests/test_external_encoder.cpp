// =============================================================================
// SYNWAVE - tests/test_external_encoder.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/external_encoder.hpp"

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "synwave/aac_stages.hpp"

using namespace synwave::encoder;

namespace {

std::vector<std::uint8_t> super_frame(unsigned seed) {
    const dabplus::AudioParams p{true, false, true, false, 0};
    const std::size_t payload = dabplus::au_payload_bytes(p, 64);
    std::vector<AccessUnit> aus(6);
    for (std::size_t i = 0; i < 6; ++i) {
        const std::size_t size = payload / 6 + (i < payload % 6 ? 1 : 0);
        aus[i].bytes = aac::silent_access_unit(true, size);
        aus[i].bytes.back() = static_cast<std::uint8_t>(seed);  // tells the frames apart
    }
    std::vector<std::uint8_t> out;
    return dabplus::build_super_frame(p, 64, aus, out).empty() ? out : std::vector<std::uint8_t>();
}

}  // namespace

int main() {
    const std::vector<std::uint8_t> a = super_frame(1);
    const std::vector<std::uint8_t> b = super_frame(2);
    CHECK(a.size() == 960 && b.size() == 960 && a != b);

    // Rubbish before, a damaged frame between and uneven pieces: only the good frames come out, in order.
    std::vector<std::uint8_t> stream(37, 0x11);
    stream.insert(stream.end(), a.begin(), a.end());
    std::vector<std::uint8_t> damaged = a;
    damaged[500] ^= 1;
    stream.insert(stream.end(), damaged.begin(), damaged.end());
    stream.insert(stream.end(), b.begin(), b.end());
    external::SuperFrameStream finder(64);
    std::vector<std::vector<std::uint8_t>> found;
    for (std::size_t at = 0; at < stream.size(); at += 101) {
        finder.push(stream.data() + at, std::min<std::size_t>(101, stream.size() - at), found);
    }
    CHECK(found.size() == 2 && found[0] == a && found[1] == b);
    CHECK(finder.accepted() == 2 && finder.dropped_bytes() == 37 + 960);
    external::SuperFrameStream unusable(12);
    unusable.push(a.data(), a.size(), found);
    CHECK(found.size() == 2 && unusable.dropped_bytes() == a.size());

    external::Settings settings;
    std::ifstream example(SYNWAVE_ENCODER_EXAMPLE_EXTERNAL);
    std::stringstream content;
    content << example.rdbuf();
    CHECK(example.good() || example.eof());
    CHECK(external::parse_settings(content.str(), settings).empty());
    CHECK(!settings.enabled && settings.bitrate_kbps == 64);
    CHECK(external::parse_settings("enabled = on", settings) == "command must not be empty when enabled is on");
    CHECK(external::parse_settings("bitrate_kbps = 200", settings) == "bitrate_kbps must be a multiple of 8 from 8 to 192");
    CHECK(external::parse_settings("x = 1", settings) == "line 1: unknown key x");
    CHECK(external::parse_settings("enabled", settings) == "line 1: expected key = value");

    // A real process as the external program: it writes a file of two super frames to its standard output.
    {
        std::ofstream file("external_frames.bin", std::ios::binary);
        file.write(reinterpret_cast<const char*>(a.data()), static_cast<std::streamsize>(a.size()));
        file.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    }
    external::Process process;
    CHECK(process.start(settings) == "the external encoder is off (enabled = off)");
    settings.enabled = true;
    settings.command = std::string("\"") + SYNWAVE_CMAKE_COMMAND + "\" -E cat external_frames.bin";
#ifdef _WIN32
    settings.command = "\"" + settings.command + "\"";  // the command shell of Windows removes one pair
#endif
    CHECK(process.start(settings).empty());
    CHECK(process.start(settings) == "already running");
    std::vector<std::vector<std::uint8_t>> read;
    while (process.read(read)) {
    }
    CHECK(process.stop() == 0);
    CHECK(process.stop() == -1);
    CHECK(read.size() == 2 && read[0] == a && read[1] == b);
    return 0;
}
