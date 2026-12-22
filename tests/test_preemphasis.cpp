// =============================================================================
// SYNWAVE - tests/test_preemphasis.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/preemphasis.hpp"

#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>

#include "check.hpp"

namespace {

namespace test = synwave::test;

// Gain in decibels of the filter for a sine of `hz`, measured over a whole number of periods after the start-up has settled.
double gain_db(double tau_us, double pole_us, double rate, double hz) {
    synwave::encoder::Preemphasis filter(tau_us, pole_us, rate);
    const std::size_t settle = static_cast<std::size_t>(rate * 0.05);
    const std::size_t window = static_cast<std::size_t>(rate * 0.1);
    std::vector<double> out(window);
    for (std::size_t n = 0; n < settle + window; ++n) {
        const double y = filter.process(std::sin(test::kTwoPi * hz * static_cast<double>(n) / rate));
        if (n >= settle) {
            out[n - settle] = y;
        }
    }
    // The window starts `settle` samples in: that is a whole number of periods for the frequencies used (multiples of 20 Hz).
    return test::decibels(test::amplitude(out, hz, rate));
}

// The analogue response the filter stands for.
double analogue_db(double tau_us, double pole_us, double hz) {
    const double w = test::kTwoPi * hz;
    const double num = std::sqrt(1.0 + (w * tau_us * 1e-6) * (w * tau_us * 1e-6));
    const double den = std::sqrt(1.0 + (w * pole_us * 1e-6) * (w * pole_us * 1e-6));
    return test::decibels(num / den);
}

}  // namespace

int main() {
    using synwave::encoder::Preemphasis;

    // With no time constant the signal passes unchanged.
    Preemphasis off(0.0, 4.0, 192000.0);
    CHECK(!off.enabled());
    CHECK(off.process(0.25) == 0.25);

    // Bad values and too low a rate are refused.
    bool thrown = false;
    try {
        Preemphasis low(50.0, 4.0, 48000.0);
    } catch (const std::invalid_argument&) {
        thrown = true;
    }
    CHECK(thrown);
    thrown = false;
    try {
        Preemphasis negative(-1.0, 4.0, 192000.0);
    } catch (const std::invalid_argument&) {
        thrown = true;
    }
    CHECK(thrown);

    // The analogue boost at 15 kHz is about 13 dB for 50 us (pole 4 us).
    CHECK(std::abs(analogue_db(50.0, 4.0, 15000.0) - 13.1) < 0.7);

    // At 192 kHz the digital response follows the analogue one within 0.5 dB up to 15 kHz.
    for (const double tau : {50.0, 75.0}) {
        for (const double hz : {100.0, 1000.0, 3000.0, 10000.0, 15000.0}) {
            CHECK(std::abs(gain_db(tau, 4.0, 192000.0, hz) - analogue_db(tau, 4.0, hz)) < 0.5);
        }
    }

    // At 96 kHz the match is within 1.5 dB.
    for (const double tau : {50.0, 75.0}) {
        for (const double hz : {100.0, 1000.0, 3000.0, 10000.0, 15000.0}) {
            CHECK(std::abs(gain_db(tau, 4.0, 96000.0, hz) - analogue_db(tau, 4.0, hz)) < 1.5);
        }
    }

    // The gain at low frequency is 0 dB and rises with frequency; 75 us boosts more than 50 us.
    CHECK(std::abs(gain_db(50.0, 4.0, 192000.0, 100.0)) < 0.05);
    CHECK(gain_db(50.0, 4.0, 192000.0, 15000.0) > gain_db(50.0, 4.0, 192000.0, 3000.0));
    CHECK(gain_db(75.0, 4.0, 192000.0, 15000.0) > gain_db(50.0, 4.0, 192000.0, 15000.0));

    // A constant input comes out unchanged (0 dB at DC) once settled; reset clears the memory.
    Preemphasis dc(50.0, 4.0, 192000.0);
    double last = 0.0;
    for (int n = 0; n < 5000; ++n) {
        last = dc.process(0.5);
    }
    CHECK(std::abs(last - 0.5) < 1e-6);
    dc.reset();
    Preemphasis fresh(50.0, 4.0, 192000.0);
    CHECK(dc.process(0.3) == fresh.process(0.3));
    return 0;
}
