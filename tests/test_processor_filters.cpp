// =============================================================================
// SYNWAVE - tests/test_processor_filters.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include <array>
#include <cmath>
#include <complex>
#include <random>
#include <vector>

#include "check.hpp"
#include "synwave/dsp.hpp"
#include "synwave/multiband.hpp"

namespace {

// Level in dB of the response to an impulse, at one frequency.
double level_db(const std::vector<double>& impulse, double hz, double rate) {
    std::complex<double> sum = 0.0;
    for (std::size_t n = 0; n < impulse.size(); ++n) {
        sum += impulse[n] * std::polar(1.0, -synwave::test::kTwoPi * hz * static_cast<double>(n) / rate);
    }
    return synwave::test::decibels(std::abs(sum));
}

}  // namespace

int main() {
    using namespace synwave::encoder;
    const std::vector<double> grid = {30, 40, 60, 90, 120, 170, 250, 350, 500, 700, 1000, 1400, 2000, 2800, 4000, 5000, 6000, 8000, 10000, 12000, 15000};

    // The sum of the five bands is flat within 0.5 dB, at the default crossovers and at both ends of their ranges.
    for (const double octave : {1.0, 0.5, 2.0}) {
        std::array<double, kBands - 1> hz = ProcessorPreset().crossover_hz;
        for (double& value : hz) {
            value *= octave;
        }
        Crossover crossover(hz);
        std::vector<double> sum(32768, 0.0);
        for (std::size_t n = 0; n < sum.size(); ++n) {
            for (const double band : crossover.process(n == 0 ? 1.0 : 0.0)) {
                sum[n] += band;
            }
        }
        for (const double f : grid) {
            CHECK(std::fabs(level_db(sum, f, kProcessorInputRateHz)) < 0.5);
        }
    }

    // The bands do split: a 60 Hz tone is in the first band, a 12 kHz tone in the last.
    Crossover split(ProcessorPreset().crossover_hz);
    std::array<std::vector<double>, kBands> bands;
    for (std::size_t n = 0; n < 32768; ++n) {
        const auto out = split.process(n == 0 ? 1.0 : 0.0);
        for (std::size_t b = 0; b < kBands; ++b) {
            bands[b].push_back(out[b]);
        }
    }
    CHECK(level_db(bands[0], 60, 48000) > -1.0 && level_db(bands[4], 60, 48000) < -60.0);
    CHECK(level_db(bands[4], 12000, 48000) > -1.0 && level_db(bands[0], 12000, 48000) < -60.0);

    // Up-sampling by four keeps the level of the audio band and removes the first image.
    dsp::Upsampler4 up;
    std::vector<double> impulse;
    for (std::size_t n = 0; n < 64; ++n) {
        std::array<double, 4> out{};
        up.process(n == 0 ? 1.0 : 0.0, out);
        for (const double value : out) {
            impulse.push_back(value / 4.0);
        }
    }
    for (const double f : grid) {
        CHECK(std::fabs(level_db(impulse, f, 192000)) < 0.1);
    }
    CHECK(level_db(impulse, 33000, 192000) < -60.0);

    // The filter of the clipper: flat to 15 kHz, strongly down at the 19 kHz pilot.
    const std::vector<double> h = dsp::kaiser_low_pass(255, 16800.0, 192000.0, 8.0);
    CHECK(std::fabs(level_db(h, 15000, 192000)) < 0.2);
    CHECK(level_db(h, 19000, 192000) < -60.0);
    dsp::SymmetricFir fir(h);
    CHECK(fir.delay() == 127);
    for (std::size_t n = 0; n < h.size(); ++n) {
        CHECK(std::fabs(fir.process(n == 0 ? 1.0 : 0.0) - h[n]) < 1e-12);
    }

    // The look-ahead limiter never passes its ceiling, with or without look-ahead.
    std::mt19937 random(7);
    std::uniform_real_distribution<double> uniform(-4.0, 4.0);
    for (const std::size_t lookahead : {0U, 1U, 48U, 192U}) {
        dsp::PeakLimiter limiter(lookahead, 20.0, 48000.0);
        CHECK(limiter.delay() == lookahead);
        for (int n = 0; n < 20000; ++n) {
            double left = n % 997 == 0 ? uniform(random) * 2.0 : uniform(random) / 8.0;
            double right = n % 1499 == 0 ? uniform(random) : 0.0;
            limiter.process(left, right, 0.5);
            CHECK(std::fabs(left) <= 0.5 && std::fabs(right) <= 0.5);
        }
    }
    return 0;
}
