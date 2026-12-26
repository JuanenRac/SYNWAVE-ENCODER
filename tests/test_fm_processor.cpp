// =============================================================================
// SYNWAVE - tests/test_fm_processor.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "synwave/fm_processor.hpp"

namespace {

using namespace synwave::encoder;
using Signal = std::function<float(std::size_t)>;

std::vector<float> stereo(std::size_t frames, const Signal& signal) {
    std::vector<float> out;
    out.reserve(frames * 2);
    for (std::size_t n = 0; n < frames; ++n) {
        const float value = signal(n);
        out.push_back(value);
        out.push_back(value);
    }
    return out;
}

std::vector<float> run(FmProcessor& processor, const std::vector<float>& input) {
    std::vector<float> out;
    processor.process(input.data(), input.size(), out);
    return out;
}

double peak_of(const std::vector<float>& x) {
    double peak = 0.0;
    for (const float value : x) {
        if (!std::isfinite(value)) {
            return std::numeric_limits<double>::infinity();
        }
        peak = std::max(peak, std::fabs(static_cast<double>(value)));
    }
    return peak;
}

Signal tone(double hz, double amplitude) {
    return [=](std::size_t n) { return static_cast<float>(amplitude * std::sin(synwave::test::kTwoPi * hz * static_cast<double>(n) / 48000.0)); };
}

Signal noise(double amplitude, unsigned seed) {
    return [random = std::mt19937(seed), amplitude](std::size_t) mutable {
        std::uniform_real_distribution<double> uniform(-amplitude, amplitude);
        return static_cast<float>(uniform(random));
    };
}

// Strength of one frequency in the left channel of the output, under a Hann window, relative to full scale.
double spectrum_db(const std::vector<float>& out, std::size_t from, std::size_t count, double hz) {
    double re = 0.0;
    double im = 0.0;
    for (std::size_t n = 0; n < count; ++n) {
        const double window = 0.5 - 0.5 * std::cos(synwave::test::kTwoPi * static_cast<double>(n) / static_cast<double>(count));
        const double angle = synwave::test::kTwoPi * hz * static_cast<double>(n) / kProcessorOutputRateHz;
        const double value = window * out[2 * (from + n)];
        re += value * std::cos(angle);
        im += value * std::sin(angle);
    }
    return synwave::test::decibels(4.0 * std::hypot(re, im) / static_cast<double>(count) + 1e-12);
}

int ceiling_is_never_passed() {
    for (const double tau : {50.0, 75.0}) {
        for (const double ceiling : {1.0, 0.6}) {
            ProcessorStation station;
            station.preemphasis_us = tau;
            station.ceiling = ceiling;
            ProcessorPreset loud;
            loud.drive_db = 12.0;
            loud.input_gain_db = 12.0;
            const std::vector<Signal> signals = {
                tone(1000, 1.0), tone(15000, 1.0), noise(1.0, 3),
                [](std::size_t n) { return static_cast<float>(std::sin(3.14159 * 0.45 * static_cast<double>(n) * static_cast<double>(n) / 24000.0)); },
                [](std::size_t n) { return n % 4800 < 48 ? (n % 2 == 0 ? 4.0F : -4.0F) : 0.001F; },
                [](std::size_t n) { return n % 96 < 48 ? 1.0F : -1.0F; }};
            for (const Signal& signal : signals) {
                FmProcessor processor(station, loud);
                const std::vector<float> out = run(processor, stereo(9600, signal));
                CHECK(out.size() == 9600 * 4 * 2);
                CHECK(peak_of(out) <= ceiling + 1e-6);
                CHECK(peak_of(out) > 0.3 * ceiling);
            }
        }
    }
    return 0;
}

int little_is_left_at_the_pilot() {
    ProcessorPreset loud;
    loud.drive_db = 9.0;
    FmProcessor processor(ProcessorStation(), loud);
    const std::vector<float> out = run(processor, stereo(24000, noise(1.0, 11)));
    double pilot = 0.0;
    double audio = 0.0;
    int count = 0;
    for (double hz = 18900.0; hz <= 19100.0; hz += 25.0, ++count) {
        pilot += std::pow(10.0, spectrum_db(out, 24000, 65536, hz) / 10.0);
        audio += std::pow(10.0, spectrum_db(out, 24000, 65536, hz - 13000.0) / 10.0);
    }
    const double below = 10.0 * std::log10(pilot / audio);
    std::printf("around 19 kHz, relative to around 6 kHz: %.1f dB (noise driven into the clipper)\n", below);
    CHECK(count == 9 && below < -40.0);
    return 0;
}

int silence_does_not_raise_the_noise() {
    FmProcessor processor;
    run(processor, stereo(48000, tone(1000, 0.05)));
    ProcessorMeters before;
    CHECK(processor.take_meters(before));
    CHECK(before.agc_gain_db > 0.5);
    run(processor, stereo(48000, noise(0.001, 5)));  // about -65 dBFS, under the gate
    ProcessorMeters after;
    CHECK(processor.take_meters(after));
    CHECK(after.agc_gain_db < before.agc_gain_db + 0.2);
    const std::vector<float> back = run(processor, stereo(4800, tone(1000, 0.05)));
    CHECK(peak_of(back) <= 1.0);
    return 0;
}

int presets_change_on_air() {
    FmProcessor processor;
    ProcessorPreset other;
    other.name = "other";
    other.drive_db = 6.0;
    other.phase_rotator = false;
    other.crossover_hz = {200.0, 800.0, 3000.0, 9000.0};

    ProcessorPreset broken = other;
    broken.ratio = 0.0;
    CHECK(!processor.set_preset(broken).empty());
    CHECK(processor.preset().name == "neutral" && !processor.fading());

    const std::vector<float> input = stereo(48, tone(1000, 0.5));
    std::vector<float> out;
    for (int change = 0; change < 1000; ++change) {
        CHECK(processor.set_preset(change % 2 == 0 ? other : ProcessorPreset()).empty());
        processor.process(input.data(), input.size(), out);
    }
    CHECK(peak_of(out) <= 1.0);

    // No click: with a steady tone, no step between two samples is much larger than the tone itself can make.
    FmProcessor steady;
    const std::vector<float> second = stereo(24000, tone(1000, 0.3));
    std::vector<float> faded;
    for (std::size_t at = 0; at < second.size(); at += 9600) {
        CHECK(steady.set_preset((at / 9600) % 2 == 0 ? other : ProcessorPreset()).empty());
        CHECK(steady.process(second.data() + at, std::min<std::size_t>(9600, second.size() - at), faded));
    }
    double step = 0.0;
    for (std::size_t n = 2 * 4000; n < faded.size(); n += 2) {
        step = std::max(step, std::fabs(static_cast<double>(faded[n]) - faded[n - 2]));
    }
    std::printf("largest step between samples during preset changes: %.4f\n", step);
    CHECK(step < 0.25);
    return 0;
}

int overload_takes_the_minimal_chain_and_comes_back() {
    ProcessorStation station;
    station.cpu_recover_s = 0.2;
    ProcessorPreset loud;
    loud.drive_db = 12.0;
    FmProcessor processor(station, loud);
    const double latency = processor.latency_ms();
    const std::vector<float> block = stereo(4800, noise(1.0, 9));  // 100 ms
    CHECK(peak_of(run(processor, block)) <= 1.0);
    processor.report_load(0.95);
    CHECK(processor.mode() == ChainMode::Minimal);
    CHECK(peak_of(run(processor, block)) <= 1.0);
    ProcessorMeters meters;
    CHECK(processor.take_meters(meters));
    CHECK(meters.mode == ChainMode::Minimal && meters.cpu_alarm && meters.cpu_load == 0.95);
    CHECK(processor.latency_ms() == latency);

    // Between the two thresholds it does not count as stable.
    processor.report_load(0.8);
    run(processor, stereo(14400, tone(500, 0.2)));
    CHECK(processor.mode() == ChainMode::Minimal);
    processor.report_load(0.5);
    run(processor, stereo(9000, tone(500, 0.2)));
    CHECK(processor.mode() == ChainMode::Minimal);
    CHECK(peak_of(run(processor, stereo(1000, tone(500, 0.2)))) <= 1.0);
    CHECK(processor.mode() == ChainMode::Full);

    processor.report_load(std::numeric_limits<double>::quiet_NaN());
    CHECK(processor.mode() == ChainMode::Minimal);
    return 0;
}

int latency_is_fixed_and_as_published() {
    ProcessorStation station;
    station.preemphasis_us = 0.0;
    ProcessorPreset plain;
    plain.phase_rotator = false;
    plain.agc_enabled = false;
    FmProcessor processor(station, plain);
    CHECK(processor.latency_ms() < 20.0);
    processor.report_load(1.0);  // the minimal chain: no crossovers, so the peak of an impulse shows the delay
    run(processor, stereo(4800, [](std::size_t) { return 0.0F; }));
    const std::vector<float> out = run(processor, stereo(2400, [](std::size_t n) { return n == 0 ? 0.3F : 0.0F; }));
    std::size_t at = 0;
    for (std::size_t n = 0; n < out.size(); n += 2) {
        if (std::fabs(out[n]) > std::fabs(out[at])) {
            at = n;
        }
    }
    const double measured = 1000.0 * static_cast<double>(at / 2) / kProcessorOutputRateHz;
    std::printf("latency: published %.3f ms, measured %.3f ms\n", processor.latency_ms(), measured);
    CHECK(std::fabs(measured - processor.latency_ms()) < 0.3);
    return 0;
}

int inputs_meters_and_gain() {
    FmProcessor processor;
    std::vector<float> out;
    CHECK(!processor.process(nullptr, 2, out));
    const float odd[3] = {0.0F, 0.0F, 0.0F};
    CHECK(!processor.process(odd, 3, out) && out.empty());

    ProcessorMeters meters;
    run(processor, stereo(100, tone(1000, 0.5)));
    CHECK(!processor.take_meters(meters));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK(peak_of(run(processor, stereo(4800, [=](std::size_t n) { return n % 100 == 0 ? nan : (n % 101 == 0 ? inf : 0.1F); }))) <= 1.0);
    CHECK(processor.take_meters(meters));
    CHECK(meters.bad_samples > 0 && meters.output_peak > 0.0 && meters.mode == ChainMode::Full && !meters.cpu_alarm);
    CHECK(!processor.take_meters(meters));

    CHECK(!processor.set_output_gain_db(1.0));
    CHECK(!processor.set_output_gain_db(nan));
    CHECK(processor.set_output_gain_db(-12.0));
    run(processor, stereo(4800, noise(1.0, 2)));
    CHECK(peak_of(run(processor, stereo(4800, noise(1.0, 2)))) <= 0.26);

    // The result does not depend on how the audio is cut into blocks.
    FmProcessor whole;
    FmProcessor pieces;
    const std::vector<float> input = stereo(4800, noise(0.8, 4));
    const std::vector<float> a = run(whole, input);
    std::vector<float> b;
    for (std::size_t at = 0; at < input.size(); at += 14) {
        CHECK(pieces.process(input.data() + at, std::min<std::size_t>(14, input.size() - at), b));
    }
    CHECK(a == b);

    ProcessorStation bad;
    bad.ceiling = 2.0;
    bool threw = false;
    try {
        FmProcessor impossible(bad);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
    return 0;
}

int band_agc_and_switches() {
    ProcessorPreset plain;
    plain.phase_rotator = false;
    plain.agc_enabled = false;
    ProcessorPreset levelled = plain;
    levelled.band_agc = true;
    levelled.band_agc_up_db_per_s = 10.0;
    levelled.band_agc_down_db_per_s = 20.0;

    // A quiet tone in the second band is raised, a loud one in the fourth is turned down, each within the range.
    FmProcessor quiet(ProcessorStation(), levelled);
    run(quiet, stereo(96000, tone(250, 0.02)));
    ProcessorMeters meters;
    CHECK(quiet.take_meters(meters));
    CHECK(meters.band_agc_gain_db[1] > 5.9 && meters.band_agc_gain_db[1] <= 6.0 && std::fabs(meters.band_agc_gain_db[3]) < 0.1);
    FmProcessor loud(ProcessorStation(), levelled);
    run(loud, stereo(96000, tone(3000, 0.9)));
    CHECK(loud.take_meters(meters));
    CHECK(meters.band_agc_gain_db[3] < -5.9 && meters.band_agc_gain_db[3] >= -6.0);

    // Under the gate nothing is raised; switched off, the gain is zero.
    FmProcessor silent(ProcessorStation(), levelled);
    run(silent, stereo(48000, noise(0.001, 21)));
    CHECK(silent.take_meters(meters));
    for (const double gain : meters.band_agc_gain_db) {
        CHECK(gain == 0.0);
    }
    CHECK(loud.set_preset(plain).empty());
    run(loud, stereo(9600, tone(3000, 0.9)));
    CHECK(loud.take_meters(meters) && meters.band_agc_gain_db[3] == 0.0);

    // Off is the sound as it was, sample by sample.
    ProcessorPreset unused = plain;
    unused.band_agc_range_db = 12.0;
    FmProcessor before(ProcessorStation(), plain);
    FmProcessor after(ProcessorStation(), unused);
    const std::vector<float> input = stereo(9600, noise(0.8, 22));
    CHECK(run(before, input) == run(after, input));

    // Each switch off: the compressor reports nothing, the latency stays and the ceiling still holds.
    ProcessorStation station;
    station.ceiling = 0.8;
    ProcessorPreset open = levelled;
    open.multiband_compressor = false;
    open.band_limiters = false;
    open.drive_db = 12.0;
    open.input_gain_db = 12.0;
    FmProcessor bare(station, open);
    CHECK(bare.latency_ms() == before.latency_ms());
    CHECK(peak_of(run(bare, stereo(48000, noise(1.0, 23)))) <= 0.8 + 1e-6);
    CHECK(bare.take_meters(meters));
    for (const double reduction : meters.band_reduction_db) {
        CHECK(reduction == 0.0);
    }
    return 0;
}

}  // namespace

int main() {
    return ceiling_is_never_passed() || little_is_left_at_the_pilot() || silence_does_not_raise_the_noise() || presets_change_on_air() ||
           overload_takes_the_minimal_chain_and_comes_back() || latency_is_fixed_and_as_published() || inputs_meters_and_gain() || band_agc_and_switches();
}
