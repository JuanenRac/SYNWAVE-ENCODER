// =============================================================================
// SYNWAVE - include/synwave/aac_tns.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Temporal noise shaping (ISO/IEC 14496-3): where the sound of a long frame changes a lot with time, the spectrum is
// predicted from the line before it along frequency, and the decoder undoes that with the filter written in the stream. The
// quantising noise then follows the shape of the sound in time and does not spread over the whole frame. One filter, upwards,
// for long, start and stop windows; short windows carry none. Written from the standard.
namespace synwave::encoder::aac::tns {

constexpr unsigned kMaxOrder = 12;        // of a long window in AAC LC
constexpr unsigned kResolution = 4;       // bits of a coefficient
constexpr double kStartHz = 1500.0;       // the filter leaves the lowest frequencies alone
constexpr double kLeastGain = 1.4;        // of prediction, to be worth the bits
constexpr double kLeastPeakiness = 2.0;   // loudest sixteenth of the frame over their mean
constexpr double kPi = 3.14159265358979323846;

// The filter of one channel of one frame as it goes in the stream. Order 0: none.
struct Filter {
    unsigned length = 0;  // in scale factor bands, down from the top of the table
    unsigned order = 0;
    std::array<int, kMaxOrder> index{};  // the reflection coefficients, -8 to 7
};

// The value that an index stands for, as a decoder takes it.
inline double value_of(int index) {
    constexpr double half = 1U << (kResolution - 1);
    const double factor = index >= 0 ? (half - 0.5) / (kPi / 2.0) : (half + 0.5) / (kPi / 2.0);
    return std::sin(static_cast<double>(index) / factor);
}

inline int index_of(double reflection) {
    constexpr double half = 1U << (kResolution - 1);
    const double angle = std::asin(std::clamp(reflection, -1.0, 1.0));
    const double factor = angle >= 0 ? (half - 0.5) / (kPi / 2.0) : (half + 0.5) / (kPi / 2.0);
    return std::clamp(static_cast<int>(std::lround(angle * factor)), -8, 7);
}

// The coefficients of the prediction from the reflection coefficients of a filter: a[0] = 1.
inline std::array<double, kMaxOrder + 1> prediction_of(const Filter& filter) {
    std::array<double, kMaxOrder + 1> a{1.0};
    for (unsigned m = 1; m <= filter.order; ++m) {
        const double k = value_of(filter.index[m - 1]);
        const std::array<double, kMaxOrder + 1> before = a;
        for (unsigned i = 1; i < m; ++i) {
            a[i] = before[i] + k * before[m - i];
        }
        a[m] = k;
    }
    return a;
}

// The energy that the filter of the decoder gives to white noise: the sum of the squares of its impulse response.
inline double noise_gain(const std::array<double, kMaxOrder + 1>& a, unsigned order) {
    std::array<double, kMaxOrder + 1> past{};
    double sum = 0.0;
    for (int n = 0; n < 256; ++n) {
        double y = n == 0 ? 1.0 : 0.0;
        for (unsigned i = 1; i <= order; ++i) {
            y -= a[i] * past[i];
        }
        for (unsigned i = order; i > 1; --i) {
            past[i] = past[i - 1];
        }
        past[1] = y;
        sum += y * y;
    }
    return sum;
}

// How much the energy of a signal is gathered in part of its time: the loudest of sixteen pieces over their mean.
inline double peakiness(const double* x, std::size_t size) {
    constexpr std::size_t kPieces = 16;
    double loudest = 0.0;
    double total = 0.0;
    for (std::size_t p = 0; p < kPieces; ++p) {
        double energy = 0.0;
        for (std::size_t n = p * size / kPieces; n < (p + 1) * size / kPieces; ++n) {
            energy += x[n] * x[n];
        }
        loudest = std::max(loudest, energy);
        total += energy;
    }
    return total > 0.0 ? loudest * kPieces / total : 0.0;
}

// Looks for a filter over the lines [from, to) of a spectrum and, when one is worth it, leaves the prediction error there.
// `bands_down` is the length written for those lines. The result has order 0 when the spectrum was left alone.
inline Filter shape(std::vector<double>& x, std::size_t from, std::size_t to, unsigned bands_down) {
    Filter out;
    if (to <= from + 4 * kMaxOrder || to > x.size()) {
        return out;
    }
    // Autocorrelation along frequency, with a gentle lag window so that the filter does not follow single lines.
    std::array<double, kMaxOrder + 1> r{};
    for (unsigned lag = 0; lag <= kMaxOrder; ++lag) {
        for (std::size_t n = from + lag; n < to; ++n) {
            r[lag] += x[n] * x[n - lag];
        }
        r[lag] *= std::exp(-0.5 * (0.1 * lag) * (0.1 * lag));
    }
    if (!(r[0] > 1.0)) {
        return out;
    }
    // Levinson and Durbin.
    std::array<double, kMaxOrder + 1> a{1.0};
    std::array<double, kMaxOrder> reflection{};
    double error = r[0];
    for (unsigned m = 1; m <= kMaxOrder && error > 0.0; ++m) {
        double sum = r[m];
        for (unsigned i = 1; i < m; ++i) {
            sum += a[i] * r[m - i];
        }
        const double k = std::clamp(-sum / error, -0.98, 0.98);
        const std::array<double, kMaxOrder + 1> before = a;
        for (unsigned i = 1; i < m; ++i) {
            a[i] = before[i] + k * before[m - i];
        }
        a[m] = k;
        reflection[m - 1] = k;
        error *= 1.0 - k * k;
    }
    if (!(error > 0.0) || r[0] / error < kLeastGain) {
        return out;
    }
    for (unsigned m = 0; m < kMaxOrder; ++m) {
        out.index[m] = index_of(reflection[m]);
        if (out.index[m] != 0) {
            out.order = m + 1;
        }
    }
    if (out.order == 0) {
        return out;
    }
    out.length = bands_down;
    const std::array<double, kMaxOrder + 1> used = prediction_of(out);
    const std::vector<double> original(x.begin() + static_cast<std::ptrdiff_t>(from), x.begin() + static_cast<std::ptrdiff_t>(to));
    for (std::size_t n = 0; n < original.size(); ++n) {
        double sum = original[n];
        for (unsigned i = 1; i <= out.order && i <= n; ++i) {
            sum += used[i] * original[n - i];
        }
        x[from + n] = sum;
    }
    return out;
}

// tns_data() of one long window.
template <class Writer>
inline void write(Writer& w, const Filter& filter) {
    w.put(1, 2);                       // n_filt
    w.put(1, 1);                       // coef_res: four bits
    w.put(filter.length, 6);
    w.put(filter.order, 5);
    w.put(0, 1);                       // direction: upwards
    w.put(0, 1);                       // coef_compress
    for (unsigned i = 0; i < filter.order; ++i) {
        w.put(static_cast<unsigned>(filter.index[i]) & 0xFU, kResolution);
    }
}

}  // namespace synwave::encoder::aac::tns
