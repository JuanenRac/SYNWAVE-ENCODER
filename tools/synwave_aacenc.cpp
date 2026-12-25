// =============================================================================
// SYNWAVE - tools/synwave_aacenc.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// DAB+ audio super frames from raw PCM with SYNWAVE's own AAC LC encoder, offline.
//   synwave-aacenc --bitrate 128 [--rate 48000|32000] [--channels 2] [--mode M] [--sbr on [--ps on]] --in pcm_s16le.raw
//                  [--psy-model improved|classic|tuned] [--tns on] [--sbr-harmonics on] [--sbr-transients on] [--sbr-coupling on] [--ps-phase on]
//                  [--sbr-header-once on]
//                  [--out programme.dabp] [--loas units.loas]
// --channels is that of the input (1 to 8; more than two are mixed down), --mode that of the programme: mono, stereo (the
// sides apart), joint_stereo (sum and difference where cheaper; the default for two channels) or parametric_stereo. The
// input samples are at the rate of --rate, or at that of --input-rate (8000 to 192000), from which they are converted.
// --loas writes the same access units in a LATM/LOAS stream, which ordinary AAC decoders read (used to check the encoder).
// --sbr on codes HE-AAC (off unless given above 48 kbit/s, always used at 48 and below), --ps on with it HE-AAC v2
// (parametric stereo, two channels only). --loas is for AAC LC only. --tns, --sbr-harmonics, --sbr-transients and
// --sbr-coupling (and, with --ps on, --ps-phase) are the further tools of synwave/coding_tools.hpp, off unless set to on.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "synwave/aac_encoder.hpp"
#include "synwave/audio_input.hpp"
#include "synwave/rate_convert.hpp"

namespace enc = synwave::encoder;

namespace {

// One AudioMuxElement with its own StreamMuxConfig in a LOAS frame (ISO/IEC 14496-3, subpart 1).
std::vector<std::uint8_t> loas(const std::vector<std::uint8_t>& unit, unsigned rate, unsigned channels) {
    enc::aac::BitWriter w;
    w.put(0, 1);  // useSameStreamMux
    w.put(0, 1);  // audioMuxVersion
    w.put(1, 1);  // allStreamsSameTimeFraming
    w.put(0, 6);  // numSubFrames
    w.put(0, 4);  // numProgram
    w.put(0, 3);  // numLayer
    w.put(2, 5);  // audio object type: AAC LC
    w.put(rate == 48000 ? 3U : 5U, 4);
    w.put(channels, 4);
    w.put(4, 3);  // frameLengthFlag (960), no core coder, no extension
    w.put(0, 3);  // frameLengthType
    w.put(0xFF, 8);  // latmBufferFullness
    w.put(0, 1);  // otherDataPresent
    w.put(0, 1);  // crcCheckPresent
    std::size_t left = unit.size();
    for (; left >= 255; left -= 255) {
        w.put(255, 8);
    }
    w.put(static_cast<unsigned>(left), 8);
    for (const std::uint8_t byte : unit) {
        w.put(byte, 8);
    }
    const std::size_t size = w.bytes().size();
    std::vector<std::uint8_t> out = {0x56, static_cast<std::uint8_t>(0xE0 | (size >> 8)), static_cast<std::uint8_t>(size & 0xFF)};
    out.insert(out.end(), w.bytes().begin(), w.bytes().end());
    return out;
}

int fail(const std::string& problem) {
    std::fprintf(stderr, "synwave-aacenc: %s\n", problem.c_str());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    unsigned bitrate = 128;
    unsigned rate = 48000;
    unsigned input_rate = 0;  // of the input samples, when it is not that of --rate
    unsigned channels = 2;
    std::string in;
    std::string out;
    std::string stream;
    std::string mode;
    bool sbr = false;
    bool ps = false;
    bool improved = true;
    bool tuned = false;
    enc::CodingTools tools;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string key = argv[i];
        const std::string value = argv[i + 1];
        const auto number = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
        if (key == "--bitrate") {
            bitrate = number;
        } else if (key == "--rate") {
            rate = number;
        } else if (key == "--input-rate") {
            if (!enc::convertible_rate(number)) {
                return fail("--input-rate must be 8000 to 192000");
            }
            input_rate = number;
        } else if (key == "--channels") {
            channels = number;
        } else if (key == "--ps-phase" && (value == "on" || value == "off")) {
            tools.phase = value == "on";
        } else if (key == "--tns" && (value == "on" || value == "off")) {
            tools.tns = value == "on";
        } else if (key == "--sbr-harmonics" && (value == "on" || value == "off")) {
            tools.harmonics = value == "on";
        } else if (key == "--sbr-transients" && (value == "on" || value == "off")) {
            tools.transients = value == "on";
        } else if (key == "--sbr-header-once" && (value == "on" || value == "off")) {
            tools.header_once = value == "on";
        } else if (key == "--sbr-coupling" && (value == "on" || value == "off")) {
            tools.coupling = value == "on";
        } else if (key == "--sbr" && (value == "on" || value == "off")) {
            sbr = value == "on";
        } else if (key == "--ps" && (value == "on" || value == "off")) {
            ps = value == "on";
        } else if (key == "--psy-model" && (value == "improved" || value == "classic" || value == "tuned")) {
            improved = value != "classic";
            tuned = value == "tuned";
        } else if (key == "--mode") {
            mode = value;
        } else if (key == "--in") {
            in = value;
        } else if (key == "--out") {
            out = value;
        } else if (key == "--loas") {
            stream = value;
        } else {
            return fail("unknown option " + key);
        }
    }
    if (channels < 1 || channels > enc::kMostChannels) {
        return fail("--channels must be 1 to 8");
    }
    bool stereo = channels != 1;
    bool mid_side = true;
    if (mode == "mono") {
        stereo = false;
    } else if (mode == "stereo") {
        stereo = true;
        mid_side = false;
    } else if (mode == "joint_stereo") {
        stereo = true;
    } else if (mode == "parametric_stereo") {
        stereo = true;
        ps = true;
    } else if (mode == "dual_mono") {
        return fail("DAB+ has no dual mono mode (ETSI TS 102 563); Layer II has one (synwave-mp2enc)");
    } else if (!mode.empty()) {
        return fail("unknown --mode " + mode);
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
    if (sbr && !stream.empty()) {
        return fail("--loas is for AAC LC only");
    }
    enc::aac::SuperFrameEncoder encoder;
    const std::string problem = encoder.configure(rate, stereo, bitrate, sbr, ps, mid_side, improved, tuned, tools);
    if (!problem.empty()) {
        return fail(problem);
    }
    pcm = enc::remix(pcm, channels, stereo ? 2U : 1U);
    channels = stereo ? 2 : 1;
    if (input_rate != 0) {
        pcm = enc::convert_rate(pcm, channels, input_rate, rate);
    }
    std::ofstream frames(out, std::ios::binary);
    std::ofstream units(stream, std::ios::binary);
    const std::size_t per_frame = encoder.samples() * channels;
    std::size_t count = 0;
    const auto begin = std::chrono::steady_clock::now();
    for (std::size_t at = 0; at + per_frame <= pcm.size(); at += per_frame, ++count) {
        std::vector<std::uint8_t> super_frame;
        const std::string error = encoder.encode(pcm.data() + at, {}, super_frame);
        if (!error.empty()) {
            return fail(error);
        }
        enc::dabplus::SuperFrame read;
        const std::string check = enc::dabplus::read_super_frame(super_frame, bitrate, read);
        if (!check.empty()) {
            return fail("super frame check: " + check);
        }
        frames.write(reinterpret_cast<const char*>(super_frame.data()), static_cast<std::streamsize>(super_frame.size()));
        for (const enc::AccessUnit& unit : read.aus) {
            const std::vector<std::uint8_t> packet = loas(unit.bytes, rate, channels);
            units.write(reinterpret_cast<const char*>(packet.data()), static_cast<std::streamsize>(packet.size()));
        }
    }
    const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    const double audio = 0.12 * static_cast<double>(count);
    std::printf("super_frames=%zu audio_s=%.2f cpu_s=%.3f realtime_factor=%.1f\n", count, audio, used, used > 0 ? audio / used : 0.0);
    return count > 0 ? 0 : fail("less than one super frame of audio");
}
