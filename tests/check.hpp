// =============================================================================
// SYNWAVE - tests/check.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#define CHECK(condition) do { if (!(condition)) { std::printf("FAIL line %d: %s\n", __LINE__, #condition); return 1; } } while (false)

namespace synwave::test {

constexpr double kTwoPi = 6.283185307179586476925286766559;

// Peak amplitude of the component at `hz` over a whole number of periods.
inline double amplitude(const std::vector<double>& x, double hz, double rate) {
    double re = 0.0;
    double im = 0.0;
    for (std::size_t n = 0; n < x.size(); ++n) {
        const double angle = kTwoPi * hz * static_cast<double>(n) / rate;
        re += x[n] * std::cos(angle);
        im += x[n] * std::sin(angle);
    }
    return 2.0 * std::abs(std::complex<double>(re, im)) / static_cast<double>(x.size());
}

inline double decibels(double ratio) { return 20.0 * std::log10(ratio); }

inline std::string read_file(const char* path) {
    std::ifstream file(path);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

}  // namespace synwave::test
