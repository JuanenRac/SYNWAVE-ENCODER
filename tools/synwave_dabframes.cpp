// =============================================================================
// SYNWAVE - tools/synwave_dabframes.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Makes and checks the files of one audio sub-channel: DAB+ super frames from access units taken as opaque bytes, and the
// frame layer of DAB audio (Layer II). The files are what synwave-muxd reads with input.N = file:... No audio is coded.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "synwave/dab_mp2.hpp"
#include "synwave/dab_test_units.hpp"
#include "synwave/text_config.hpp"

using namespace synwave::encoder;

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr const char* kUsage =
    "synwave-dabframes: the files of one DAB sub-channel. No audio is coded.\n"
    "  test-units --bitrate K --superframes N --out UNITS    test access units (not audio)\n"
    "  pack       --bitrate K --in UNITS --out FILE          DAB+ super frames from access units\n"
    "  check      --bitrate K --in FILE [--out UNITS]        check super frames, give the access units back\n"
    "  mp2-test   --bitrate K --frames N --out FILE          test Layer II frames (not audio)\n"
    "  mp2-check  --bitrate K --in FILE                      check the headers of Layer II frames\n"
    "DAB+ settings: --rate 48|32 (kHz), --sbr on|off, --mono, --ps. Layer II: --rate 48|24, --mono.\n";

int fail(const std::string& problem) {
    std::fprintf(stderr, "synwave-dabframes: %s\n", problem.c_str());
    return 1;
}

bool load(const std::string& name, Bytes& out) {
    std::ifstream in(name, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool save(const std::string& name, const Bytes& data) {
    std::ofstream out(name, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    out.flush();
    return static_cast<bool>(out);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    const std::string command = argv[1];
    std::map<std::string, std::string> options;
    bool mono = false;
    bool ps = false;
    for (int i = 2; i < argc; ++i) {
        const std::string name = argv[i];
        if (name == "--mono") {
            mono = true;
        } else if (name == "--ps") {
            ps = true;
        } else if ((name == "--bitrate" || name == "--superframes" || name == "--frames" || name == "--in" || name == "--out" ||
                    name == "--rate" || name == "--sbr") &&
                   i + 1 < argc) {
            options[name] = argv[++i];
        } else {
            std::fputs(kUsage, stderr);
            return 2;
        }
    }
    const auto number = [&options](const char* name, unsigned long limit, unsigned long& out) {
        return options.count(name) != 0 && text::to_unsigned(options[name], 10, limit, out) && out > 0;
    };
    unsigned long bitrate = 0;
    unsigned long count = 0;
    if (!number("--bitrate", 384UL, bitrate)) {
        return fail("--bitrate is needed");
    }
    const unsigned kbps = static_cast<unsigned>(bitrate);
    const std::string rate = options.count("--rate") != 0 ? options["--rate"] : "48";
    const std::string in = options["--in"];
    const std::string out = options["--out"];
    Bytes data;
    if ((command == "pack" || command == "check" || command == "mp2-check") && !load(in, data)) {
        return fail("cannot read the --in file");
    }
    if ((command == "test-units" || command == "pack" || command == "mp2-test") && out.empty()) {
        return fail("--out is needed");
    }

    if (command == "mp2-test" || command == "mp2-check") {
        mp2::Header header;
        header.bitrate_kbps = kbps;
        header.sample_rate_hz = rate == "24" ? 24000 : rate == "48" ? 48000 : 0;
        header.mode = mono ? mp2::Mode::SingleChannel : mp2::Mode::Stereo;
        std::size_t frames = 0;
        if (command == "mp2-check") {
            const std::string problem = mp2::check_stream(data, kbps, frames);
            if (!problem.empty()) {
                return fail(problem);
            }
            std::printf("MP2=PASS frames=%zu (headers and sizes only; audio and CRCs not checked)\n", frames);
            return 0;
        }
        Bytes frame;
        const std::string problem = mp2::test_frame(header, frame);
        if (!problem.empty()) {
            return fail(problem);
        }
        if (!number("--frames", 100000UL, count)) {
            return fail("--frames is needed");
        }
        for (unsigned long i = 0; i < count; ++i) {
            data.insert(data.end(), frame.begin(), frame.end());
        }
        return save(out, data) ? 0 : fail("cannot write the --out file");
    }

    dabplus::AudioParams params;
    params.sbr = options.count("--sbr") != 0 && options["--sbr"] == "on";
    params.dac_48k = rate == "48";
    params.stereo = !mono;
    params.ps = ps;
    if (rate != "48" && rate != "32") {
        return fail("--rate must be 48 or 32");
    }
    if (dabplus::au_payload_bytes(params, kbps) == 0) {
        return fail("the DAB+ settings cannot be used");
    }
    std::vector<AccessUnit> units;
    if (command == "test-units") {
        if (!number("--superframes", 100000UL, count)) {
            return fail("--superframes is needed");
        }
        units = dabplus::test_units(params, kbps, count);
        return save(out, dabplus::write_units(units)) ? 0 : fail("cannot write the --out file");
    }
    if (command == "pack") {
        std::string problem = dabplus::read_units(data, units);
        Bytes stream;
        if (problem.empty()) {
            problem = dabplus::pack_units(params, kbps, units, stream);
        }
        if (!problem.empty()) {
            return fail(problem);
        }
        return save(out, stream) ? 0 : fail("cannot write the --out file");
    }
    if (command == "check") {
        const std::string problem = dabplus::unpack_units(data, kbps, units);
        if (!problem.empty()) {
            return fail(problem);
        }
        if (!out.empty() && !save(out, dabplus::write_units(units))) {
            return fail("cannot write the --out file");
        }
        std::printf("DAB+=PASS access_units=%zu\n", units.size());
        return 0;
    }
    std::fputs(kUsage, stderr);
    return 2;
}
