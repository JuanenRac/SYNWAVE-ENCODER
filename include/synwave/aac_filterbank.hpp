// =============================================================================
// SYNWAVE - include/synwave/aac_filterbank.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace synwave::encoder::aac {

// The filter bank of AAC with 960 samples for each access unit (ISO/IEC 14496-3): the MDCT of the long window and of the
// eight short windows, the sine and the Kaiser-Bessel derived window shapes, the four window sequences and the decision of
// which one to use when the signal has an attack. Written from the definitions. It needs no table of the standard.

constexpr std::size_t kFrameSamples = 960;
constexpr std::size_t kShortSamples = 120;
constexpr std::size_t kShortWindows = 8;
constexpr double kPi = 3.141592653589793238462643383279502884;

// The values are those of window_shape and window_sequence in the bit stream.
enum class WindowShape : unsigned { Sine = 0, KaiserBessel = 1 };
enum class WindowSequence : unsigned { OnlyLong = 0, LongStart = 1, EightShort = 2, LongStop = 3 };

namespace detail {

// Discrete Fourier transform of any length, split by its prime factors (480 = 2*2*2*2*2*3*5 and 60 = 2*2*3*5 here).
class Fft {
public:
    explicit Fft(std::size_t size) : root_(size) {
        for (std::size_t i = 0; i < size; ++i) {
            root_[i] = std::polar(1.0, -2.0 * kPi * static_cast<double>(i) / static_cast<double>(size));
        }
    }
    std::vector<std::complex<double>> operator()(const std::vector<std::complex<double>>& in) const {
        std::vector<std::complex<double>> out(in.size());
        run(in.data(), 1, out.data(), in.size());
        return out;
    }

private:
    void run(const std::complex<double>* in, std::size_t stride, std::complex<double>* out, std::size_t size) const {
        if (size == 1) {
            out[0] = in[0];
            return;
        }
        std::size_t p = 2;
        while (size % p != 0) {
            ++p;
        }
        const std::size_t m = size / p;
        std::vector<std::complex<double>> part(size);
        for (std::size_t r = 0; r < p; ++r) {
            run(in + r * stride, stride * p, part.data() + r * m, m);
        }
        const std::size_t step = root_.size() / size;
        for (std::size_t k = 0; k < size; ++k) {
            std::complex<double> sum = part[k % m];
            for (std::size_t r = 1; r < p; ++r) {
                sum += part[r * m + k % m] * root_[(r * k % size) * step];
            }
            out[k] = sum;
        }
    }

    std::vector<std::complex<double>> root_;
};

// DCT-IV of an even length M: out[k] = sum over n of in[n] * cos(pi/M * (n + 1/2) * (k + 1/2)), with an FFT of M/2.
class Dct4 {
public:
    explicit Dct4(std::size_t size) : size_(size), fft_(size / 2), before_(size / 2), after_(size / 2) {
        const double m = static_cast<double>(size);
        for (std::size_t n = 0; n < size / 2; ++n) {
            before_[n] = std::polar(1.0, -kPi * (4.0 * static_cast<double>(n) + 1.0) / (4.0 * m));
            after_[n] = std::polar(1.0, -kPi * static_cast<double>(n) / m);
        }
    }
    void operator()(const double* in, double* out) const {
        std::vector<std::complex<double>> v(size_ / 2);
        for (std::size_t n = 0; n < size_ / 2; ++n) {
            v[n] = std::complex<double>(in[2 * n], in[size_ - 1 - 2 * n]) * before_[n];
        }
        const std::vector<std::complex<double>> f = fft_(v);
        for (std::size_t k = 0; k < size_ / 2; ++k) {
            const std::complex<double> w = f[k] * after_[k];
            out[2 * k] = w.real();
            out[size_ - 1 - 2 * k] = -w.imag();
        }
    }

private:
    std::size_t size_;
    Fft fft_;
    std::vector<std::complex<double>> before_;
    std::vector<std::complex<double>> after_;
};

// The modified Bessel function of the first kind and order zero, by its series.
inline double bessel_i0(double x) {
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 200 && term > sum * 1e-18; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

// The rising half of a window, `size` values. Kaiser-Bessel derived uses alpha 4 for the long and 6 for the short window.
inline std::vector<double> rising_half(WindowShape shape, std::size_t size) {
    std::vector<double> out(size);
    if (shape == WindowShape::Sine) {
        for (std::size_t n = 0; n < size; ++n) {
            out[n] = std::sin(kPi * (static_cast<double>(n) + 0.5) / (2.0 * static_cast<double>(size)));
        }
        return out;
    }
    const double alpha = size == kShortSamples ? 6.0 : 4.0;
    const double half = static_cast<double>(size) / 2.0;
    std::vector<double> sums(size + 1);
    double total = 0.0;
    for (std::size_t n = 0; n <= size; ++n) {
        const double r = (static_cast<double>(n) - half) / half;
        total += bessel_i0(kPi * alpha * std::sqrt(std::max(0.0, 1.0 - r * r)));
        sums[n] = total;
    }
    for (std::size_t n = 0; n < size; ++n) {
        out[n] = std::sqrt(sums[n] / total);
    }
    return out;
}

// Forward and inverse MDCT of M coefficients from 2 M samples, without window:
//   X[k] = 2 * sum x[n] cos(pi/M (n + 1/2 + M/2)(k + 1/2)),  y[n] = 1/M * sum X[k] cos(the same).
class Mdct {
public:
    explicit Mdct(std::size_t size) : size_(size), dct_(size) {}
    void forward(const double* x, double* out) const {
        const std::size_t h = size_ / 2;
        std::vector<double> u(size_);
        for (std::size_t n = 0; n < h; ++n) {
            u[n] = -x[3 * h - 1 - n] - x[3 * h + n];
            u[h + n] = x[n] - x[size_ - 1 - n];
        }
        dct_(u.data(), out);
        for (std::size_t k = 0; k < size_; ++k) {
            out[k] *= 2.0;
        }
    }
    void inverse(const double* coefficients, double* out) const {
        const std::size_t h = size_ / 2;
        std::vector<double> y(size_);
        dct_(coefficients, y.data());
        const double scale = 1.0 / static_cast<double>(size_);
        for (std::size_t n = 0; n < h; ++n) {
            out[n] = scale * y[h + n];
            out[h + n] = -scale * y[size_ - 1 - n];
            out[size_ + n] = -scale * y[h - 1 - n];
            out[size_ + h + n] = -scale * y[n];
        }
    }

private:
    std::size_t size_;
    Dct4 dct_;
};

struct Tables {
    Mdct long_transform{kFrameSamples};
    Mdct short_transform{kShortSamples};
    std::array<std::vector<double>, 2> long_half{rising_half(WindowShape::Sine, kFrameSamples),
                                                 rising_half(WindowShape::KaiserBessel, kFrameSamples)};
    std::array<std::vector<double>, 2> short_half{rising_half(WindowShape::Sine, kShortSamples),
                                                  rising_half(WindowShape::KaiserBessel, kShortSamples)};
};

inline const Tables& tables() {
    static const Tables all;
    return all;
}

// The 1920 point window of a long sequence. The left half takes the shape of the previous block, the right half its own.
inline std::vector<double> long_window(WindowSequence sequence, WindowShape previous, WindowShape shape) {
    const Tables& t = tables();
    constexpr std::size_t flat = (kFrameSamples - kShortSamples) / 2;  // 420
    const auto left = static_cast<std::size_t>(previous);
    const auto right = static_cast<std::size_t>(shape);
    std::vector<double> w(2 * kFrameSamples, 0.0);
    for (std::size_t n = 0; n < kFrameSamples; ++n) {
        if (sequence != WindowSequence::LongStop) {
            w[n] = t.long_half[left][n];
        } else if (n >= flat) {
            w[n] = n < flat + kShortSamples ? t.short_half[left][n - flat] : 1.0;
        }
        if (sequence != WindowSequence::LongStart) {
            w[kFrameSamples + n] = t.long_half[right][kFrameSamples - 1 - n];
        } else if (n < flat) {
            w[kFrameSamples + n] = 1.0;
        } else if (n < flat + kShortSamples) {
            w[kFrameSamples + n] = t.short_half[right][kShortSamples - 1 - (n - flat)];
        }
    }
    return w;
}

// The window of one of the eight short blocks: only the first one still overlaps with the shape of the previous block.
inline std::vector<double> short_window(std::size_t index, WindowShape previous, WindowShape shape) {
    const Tables& t = tables();
    const auto left = static_cast<std::size_t>(index == 0 ? previous : shape);
    const auto right = static_cast<std::size_t>(shape);
    std::vector<double> w(2 * kShortSamples);
    for (std::size_t n = 0; n < kShortSamples; ++n) {
        w[n] = t.short_half[left][n];
        w[kShortSamples + n] = t.short_half[right][kShortSamples - 1 - n];
    }
    return w;
}

}  // namespace detail

// The forward filter bank of one channel. Give it the 960 new samples; it returns the 960 coefficients of the block made of
// the previous and the new ones. With EightShort they are eight groups of 120, one window after the other (not interleaved
// by scale factor band, which belongs to the bit stream stage). Empty for another number of samples.
class Analysis {
public:
    std::vector<double> process(const std::vector<double>& samples, WindowSequence sequence, WindowShape shape) {
        if (samples.size() != kFrameSamples) {
            return {};
        }
        std::vector<double> block(previous_);
        block.insert(block.end(), samples.begin(), samples.end());
        std::vector<double> out(kFrameSamples);
        const detail::Tables& t = detail::tables();
        if (sequence == WindowSequence::EightShort) {
            constexpr std::size_t offset = (kFrameSamples - kShortSamples) / 2;
            for (std::size_t i = 0; i < kShortWindows; ++i) {
                const std::vector<double> w = detail::short_window(i, shape_, shape);
                std::vector<double> z(2 * kShortSamples);
                for (std::size_t n = 0; n < z.size(); ++n) {
                    z[n] = block[offset + i * kShortSamples + n] * w[n];
                }
                t.short_transform.forward(z.data(), out.data() + i * kShortSamples);
            }
        } else {
            const std::vector<double> w = detail::long_window(sequence, shape_, shape);
            for (std::size_t n = 0; n < block.size(); ++n) {
                block[n] *= w[n];
            }
            t.long_transform.forward(block.data(), out.data());
        }
        previous_ = samples;
        shape_ = shape;
        return out;
    }

private:
    std::vector<double> previous_ = std::vector<double>(kFrameSamples, 0.0);
    WindowShape shape_ = WindowShape::Sine;
};

// The inverse, as a decoder does it: windowed blocks added half over half. Returns the 960 samples that the block completes
// (those of the previous call to Analysis::process when the sequences follow each other as the standard allows).
class Synthesis {
public:
    std::vector<double> process(const std::vector<double>& coefficients, WindowSequence sequence, WindowShape shape) {
        if (coefficients.size() != kFrameSamples) {
            return {};
        }
        std::vector<double> block(2 * kFrameSamples, 0.0);
        const detail::Tables& t = detail::tables();
        if (sequence == WindowSequence::EightShort) {
            constexpr std::size_t offset = (kFrameSamples - kShortSamples) / 2;
            for (std::size_t i = 0; i < kShortWindows; ++i) {
                const std::vector<double> w = detail::short_window(i, shape_, shape);
                std::vector<double> y(2 * kShortSamples);
                t.short_transform.inverse(coefficients.data() + i * kShortSamples, y.data());
                for (std::size_t n = 0; n < y.size(); ++n) {
                    block[offset + i * kShortSamples + n] += y[n] * w[n];
                }
            }
        } else {
            const std::vector<double> w = detail::long_window(sequence, shape_, shape);
            t.long_transform.inverse(coefficients.data(), block.data());
            for (std::size_t n = 0; n < block.size(); ++n) {
                block[n] *= w[n];
            }
        }
        shape_ = shape;
        std::vector<double> out(kFrameSamples);
        for (std::size_t n = 0; n < kFrameSamples; ++n) {
            out[n] = overlap_[n] + block[n];
            overlap_[n] = block[kFrameSamples + n];
        }
        return out;
    }

private:
    std::vector<double> overlap_ = std::vector<double>(kFrameSamples, 0.0);
    WindowShape shape_ = WindowShape::Sine;
};

// Chooses the window sequence. It needs one segment of look-ahead: push() takes the next 960 samples of the channel and
// returns the sequence of the block whose new half is the segment of the push before. An attack is a sudden rise of the
// energy of the first difference within a piece of 120 samples; the thresholds are a first choice, not tuned by listening.
class BlockSwitcher {
public:
    WindowSequence push(const std::vector<double>& segment) {
        const int attack = find_attack(segment);
        // The short windows of a block cover the samples 420 to 1500 of its 1920: the end of the first half and the
        // start of the second. An attack late in a segment therefore belongs to the block after it.
        const bool next_wants = last_attack_ >= static_cast<int>(kFrameSamples / 2) ||
                                (attack >= 0 && attack < static_cast<int>(kFrameSamples / 2));
        WindowSequence now;
        if (sequence_ == WindowSequence::LongStart) {
            now = WindowSequence::EightShort;
        } else if (sequence_ == WindowSequence::EightShort) {
            now = wants_ || next_wants ? WindowSequence::EightShort : WindowSequence::LongStop;
        } else {
            now = next_wants ? WindowSequence::LongStart : WindowSequence::OnlyLong;
        }
        sequence_ = now;
        wants_ = next_wants;
        last_attack_ = attack;
        return now;
    }

private:
    // The position of the first attack in the segment, or -1.
    int find_attack(const std::vector<double>& segment) {
        int found = -1;
        for (std::size_t at = 0; at + kShortSamples <= segment.size(); at += kShortSamples) {
            double energy = 0.0;
            for (std::size_t n = at; n < at + kShortSamples; ++n) {
                const double step = segment[n] - last_sample_;
                last_sample_ = segment[n];
                energy += step * step;
            }
            if (found < 0 && energy > kFloor && energy > kRatio * average_) {
                found = static_cast<int>(at);
            }
            average_ = 0.7 * average_ + 0.3 * energy;
        }
        return found;
    }

    static constexpr double kRatio = 10.0;
    static constexpr double kFloor = 1e-3;  // for samples between -1 and +1
    double last_sample_ = 0.0;
    double average_ = 0.0;
    int last_attack_ = -1;
    bool wants_ = false;
    WindowSequence sequence_ = WindowSequence::OnlyLong;
};

}  // namespace synwave::encoder::aac
