// =============================================================================
// SYNWAVE - include/synwave/kernels.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>

// The inner loops of the DAB+ encoder, written so that the compiler turns them into vector instructions: NEON on 64 bit
// ARM and SSE2 on x86-64, which every such processor has, and on x86-64 Linux with GCC also an AVX2 copy that is picked
// when the program starts. Neither x86 copy fuses a multiplication with an addition, so both give the same bits.
#if defined(__GNUC__) && !defined(__clang__) && defined(__x86_64__) && defined(__linux__) && !defined(__SANITIZE_ADDRESS__) && \
    !defined(__SANITIZE_THREAD__)
#define SYNWAVE_VECTOR __attribute__((target_clones("avx2", "default")))
#else
#define SYNWAVE_VECTOR
#endif

#if defined(_MSC_VER)
#define SYNWAVE_RESTRICT __restrict
#else
#define SYNWAVE_RESTRICT __restrict__
#endif

namespace synwave::encoder::kernels {

// out[n] += factor * in[n]
inline void add_scaled(double* SYNWAVE_RESTRICT out, const double* SYNWAVE_RESTRICT in, double factor, std::size_t count) {
    for (std::size_t n = 0; n < count; ++n) {
        out[n] += factor * in[n];
    }
}

// The quantised magnitudes of a band: power[i] * down + 0.4054, cut at `largest`.
inline void magnitudes(const double* SYNWAVE_RESTRICT power, double down, double largest, int* SYNWAVE_RESTRICT out, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        const double v = power[i] * down + 0.4054;
        out[i] = static_cast<int>(largest < v ? largest : v);
    }
}

// What a decoder gets of a band with these magnitudes: the squared error against |x|, its energy and the largest magnitude.
// `back` holds m to the power 4/3 by magnitude. Four sums run side by side, so that no value waits for the one before it.
struct Errors {
    double noise = 0.0;
    double decoded = 0.0;
    int largest = 0;
};

inline Errors errors(const double* SYNWAVE_RESTRICT x, const int* SYNWAVE_RESTRICT m, const double* SYNWAVE_RESTRICT back, double step,
                     std::size_t count) {
    double noise[4] = {0.0, 0.0, 0.0, 0.0};
    double decoded[4] = {0.0, 0.0, 0.0, 0.0};
    int largest = 0;
    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        for (std::size_t j = 0; j < 4; ++j) {
            const double value = back[m[i + j]] * step;
            const double error = (x[i + j] < 0 ? -x[i + j] : x[i + j]) - value;
            noise[j] += error * error;
            decoded[j] += value * value;
            largest = m[i + j] > largest ? m[i + j] : largest;
        }
    }
    for (; i < count; ++i) {
        const double value = back[m[i]] * step;
        const double error = (x[i] < 0 ? -x[i] : x[i]) - value;
        noise[0] += error * error;
        decoded[0] += value * value;
        largest = m[i] > largest ? m[i] : largest;
    }
    return {(noise[0] + noise[1]) + (noise[2] + noise[3]), (decoded[0] + decoded[1]) + (decoded[2] + decoded[3]), largest};
}

// The butterflies of one radix 2 stage over one block: out[k] = a[k] + b[k] w[k] and out[k + m] = a[k] + b[k] w[k + m],
// with complex numbers kept as separate real and imaginary arrays.
inline void butterflies(const double* SYNWAVE_RESTRICT in_re, const double* SYNWAVE_RESTRICT in_im, const double* SYNWAVE_RESTRICT w_re,
                        const double* SYNWAVE_RESTRICT w_im, double* SYNWAVE_RESTRICT out_re, double* SYNWAVE_RESTRICT out_im,
                        std::size_t m) {
    for (std::size_t half = 0; half < 2; ++half) {
        for (std::size_t k = 0; k < m; ++k) {
            const std::size_t at = half * m + k;
            const double re = in_re[m + k] * w_re[at] - in_im[m + k] * w_im[at];
            const double im = in_re[m + k] * w_im[at] + in_im[m + k] * w_re[at];
            out_re[at] = in_re[k] + re;
            out_im[at] = in_im[k] + im;
        }
    }
}

}  // namespace synwave::encoder::kernels
