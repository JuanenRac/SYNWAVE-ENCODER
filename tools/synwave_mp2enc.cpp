// =============================================================================
// SYNWAVE - tools/synwave_mp2enc.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Classic DAB audio frames (MPEG Layer II) from raw 48 kHz 16 bit PCM with SYNWAVE's own encoder, offline.
//   synwave-mp2enc --bitrate 128 [--mode mono|stereo|joint_stereo|dual_mono] [--channels 2] [--rate 48000|24000] [--psy-model improved|classic]
//                  --in pcm_s16le.raw --out programme.mp2
// --channels is that of the input (1 to 8; more than two are mixed down); --mode that of the frames (without it mono input
// gives mono and anything else stereo). With dual_mono the left and right of the input are two programmes.
// --rate is that of the frames: with 24000 the 48 kHz input is halved first. --input-rate (8000 to 192000, 48000 unless
// given) converts an input at another rate to 48 kHz. The frames are what SYNWAVE-MUX reads as the
// file of a DAB sub-channel; the first one is silence, as a frame leaves one frame after its audio.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "synwave/audio_input.hpp"
#include "synwave/rate_convert.hpp"
#include "synwave/mp2_encoder.hpp"

namespace mp2 = synwave::encoder::mp2;

namespace {

int fail(const std::string& problem) {
    std::fprintf(stderr, "synwave-mp2enc: %s\n", problem.c_str());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    bool improved = true;
    mp2::Header header{48000, 128, mp2::Mode::Stereo};
    unsigned channels = 2;
    unsigned input_rate = 48000;
    std::string in;
    std::string out;
    std::string mode;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string key = argv[i];
        const std::string value = argv[i + 1];
        const auto number = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
        if (key == "--psy-model" && (value == "improved" || value == "classic")) {
            improved = value == "improved";
        } else if (key == "--bitrate") {
            header.bitrate_kbps = number;
        } else if (key == "--rate") {
            header.sample_rate_hz = number;
        } else if (key == "--input-rate") {
            if (!synwave::encoder::convertible_rate(number)) {
                return fail("--input-rate must be 8000 to 192000");
            }
            input_rate = number;
        } else if (key == "--channels") {
            channels = number;
        } else if (key == "--mode") {
            mode = value;
        } else if (key == "--in") {
            in = value;
        } else if (key == "--out") {
            out = value;
        } else {
            return fail("unknown option " + key);
        }
    }
    if (channels < 1 || channels > synwave::encoder::kMostChannels) {
        return fail("--channels must be 1 to 8");
    }
    if (mode.empty()) {
        mode = channels == 1 ? "mono" : "stereo";
    }
    if (mode == "mono") {
        header.mode = mp2::Mode::SingleChannel;
    } else if (mode == "stereo") {
        header.mode = mp2::Mode::Stereo;
    } else if (mode == "joint_stereo") {
        header.mode = mp2::Mode::JointStereo;
    } else if (mode == "dual_mono") {
        header.mode = mp2::Mode::DualChannel;
    } else {
        return fail(mode == "parametric_stereo" ? "Layer II has no parametric stereo" : "unknown --mode " + mode);
    }
    mp2::Encoder encoder;
    const std::string problem = encoder.configure(header, improved);
    if (!problem.empty()) {
        return fail(problem);
    }
    std::ifstream file(in, std::ios::binary);
    if (!file) {
        return fail("cannot read --in");
    }
    const std::vector<char> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<float> pcm(raw.size() / 2);
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        const auto word = static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[2 * i]) |
                                                     (static_cast<std::uint8_t>(raw[2 * i + 1]) << 8));
        pcm[i] = static_cast<float>(static_cast<std::int16_t>(word)) / 32767.0F;
    }
    pcm = synwave::encoder::remix(pcm, channels, encoder.channels());
    channels = encoder.channels();
    pcm = synwave::encoder::convert_rate(pcm, channels, input_rate);
    std::ofstream frames(out, std::ios::binary);
    if (!frames) {
        return fail("cannot write --out");
    }
    const std::size_t per_frame = encoder.input_samples() * channels;
    std::size_t count = 0;
    const auto begin = std::chrono::steady_clock::now();
    for (std::size_t at = 0; at + per_frame <= pcm.size(); at += per_frame, ++count) {
        std::vector<std::uint8_t> frame;
        const std::string error = encoder.encode(pcm.data() + at, {}, frame);
        if (!error.empty()) {
            return fail(error);
        }
        frames.write(reinterpret_cast<const char*>(frame.data()), static_cast<std::streamsize>(frame.size()));
    }
    const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    const double audio = static_cast<double>(count * encoder.input_samples()) / 48000.0;
    std::printf("frames=%zu audio_s=%.2f cpu_s=%.3f realtime_factor=%.1f\n", count, audio, used, used > 0 ? audio / used : 0.0);
    return count > 0 ? 0 : fail("less than one frame of audio");
}
