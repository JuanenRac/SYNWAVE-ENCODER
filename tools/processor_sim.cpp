// =============================================================================
// SYNWAVE - tools/processor_sim.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Runs the FM audio processor on a computer, on a synthetic signal or on a raw file, and prints its meters once a second.
//   processor_sim [--station FILE] [--preset FILE] [--signal tone|sweep|noise|bursts|silence] [--seconds N]
//                 [--in FILE] [--out FILE] [--load X]
// --in reads interleaved stereo 32-bit float at 48 kHz (machine byte order); --out writes the same format at 192 kHz.
// It ends with 2 if a sample left above the ceiling.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "synwave/fm_processor.hpp"

namespace {

bool slurp(const std::string& path, std::string& out) {
    std::ifstream file(path);
    if (!file) {
        return false;
    }
    std::ostringstream text;
    text << file.rdbuf();
    out = text.str();
    return true;
}

int fail(const std::string& why) {
    std::fprintf(stderr, "processor_sim: %s\n", why.c_str());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace synwave::encoder;
    ProcessorStation station;
    ProcessorPreset preset;
    std::string signal = "bursts";
    std::string in_path;
    std::string out_path;
    double seconds = 5.0;
    double load = 0.0;
    for (int i = 1; i < argc; i += 2) {
        const std::string key = argv[i];
        if (i + 1 >= argc) {
            return fail("missing value for " + key);
        }
        const std::string value = argv[i + 1];
        if (key == "--station" || key == "--preset") {
            std::string content;
            if (!slurp(value, content)) {
                return fail("cannot read " + value);
            }
            const std::string problem = key == "--station" ? parse_station(content, station) : parse_preset(content, preset);
            if (!problem.empty()) {
                return fail(value + ": " + problem);
            }
        } else if (key == "--signal") {
            signal = value;
        } else if (key == "--in") {
            in_path = value;
        } else if (key == "--out") {
            out_path = value;
        } else if (key == "--seconds") {
            if (!text::to_double(value, seconds) || !(seconds > 0.0 && seconds <= 3600.0)) {
                return fail("--seconds must be above 0 and at most 3600");
            }
        } else if (key == "--load") {
            if (!text::to_double(value, load)) {
                return fail("bad value for --load");
            }
        } else {
            return fail("unknown option " + key);
        }
    }
    if (signal != "tone" && signal != "sweep" && signal != "noise" && signal != "bursts" && signal != "silence") {
        return fail("unknown signal " + signal);
    }

    std::ifstream in;
    if (!in_path.empty()) {
        in.open(in_path, std::ios::binary);
        if (!in) {
            return fail("cannot read " + in_path);
        }
    }
    std::ofstream out;
    if (!out_path.empty()) {
        out.open(out_path, std::ios::binary);
        if (!out) {
            return fail("cannot write " + out_path);
        }
    }

    FmProcessor processor(station, preset);
    std::printf("preset %s v%lu, pre-emphasis %.0f us, latency %.2f ms\n", preset.name.c_str(), preset.version, station.preemphasis_us,
                processor.latency_ms());

    std::mt19937 random(1);
    std::uniform_real_distribution<float> uniform(-0.5F, 0.5F);
    const auto rate = static_cast<unsigned long long>(kProcessorInputRateHz);
    const auto total = static_cast<unsigned long long>(seconds * kProcessorInputRateHz);
    constexpr std::size_t kBlock = 480;  // 10 ms
    std::vector<float> block(kBlock * 2);
    std::vector<float> result;
    unsigned long long done = 0;
    unsigned long long next_report = rate;
    double peak = 0.0;
    double phase = 0.0;
    while (in_path.empty() ? done < total : static_cast<bool>(in)) {
        std::size_t values = block.size();
        if (!in_path.empty()) {
            in.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(block.size() * sizeof(float)));
            values = static_cast<std::size_t>(in.gcount()) / (2 * sizeof(float)) * 2;
        } else {
            for (std::size_t i = 0; i < kBlock; ++i) {
                const double t = static_cast<double>(done + i) / kProcessorInputRateHz;
                const double hz = signal == "sweep" ? 30.0 * std::pow(500.0, t / seconds) : 1000.0;
                phase += 2.0 * dsp::kPi * hz / kProcessorInputRateHz;
                float value = static_cast<float>(0.7 * std::sin(phase));
                if (signal == "noise") {
                    value = uniform(random);
                } else if (signal == "bursts") {
                    value = (std::fmod(t, 0.5) < 0.05 ? 2.0F : 0.02F) * uniform(random);
                } else if (signal == "silence") {
                    value = 0.0F;
                }
                block[2 * i] = value;
                block[2 * i + 1] = value;
            }
        }
        processor.report_load(load);
        result.clear();
        processor.process(block.data(), values, result);
        done += values / 2;
        if (out.is_open()) {
            out.write(reinterpret_cast<const char*>(result.data()), static_cast<std::streamsize>(result.size() * sizeof(float)));
        }
        for (const float value : result) {
            peak = std::max(peak, std::fabs(static_cast<double>(value)));
        }
        ProcessorMeters m;
        if (done >= next_report && processor.take_meters(m)) {
            next_report += rate;
            if (preset.band_agc) {
                std::printf("band agc=%+.1f/%+.1f/%+.1f/%+.1f/%+.1f dB\n", m.band_agc_gain_db[0], m.band_agc_gain_db[1],
                            m.band_agc_gain_db[2], m.band_agc_gain_db[3], m.band_agc_gain_db[4]);
            }
            std::printf("t=%llu s in=%.3f out=%.3f agc=%+.1f dB bands=%.1f/%.1f/%.1f/%.1f/%.1f dB hf=%.1f dB clip=%.2f%% %s\n", done / rate,
                        m.input_peak, m.output_peak, m.agc_gain_db, m.band_reduction_db[0], m.band_reduction_db[1], m.band_reduction_db[2],
                        m.band_reduction_db[3], m.band_reduction_db[4], m.hf_reduction_db, m.clip_percent,
                        m.mode == ChainMode::Full ? "full" : "minimal");
        }
    }
    std::printf("output peak %.6f, ceiling %.6f\n", peak, station.ceiling);
    return peak <= station.ceiling + 1e-6 ? 0 : 2;
}
