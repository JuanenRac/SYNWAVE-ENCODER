// =============================================================================
// SYNWAVE - include/synwave/ps_encoder.hpp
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

#include "synwave/aac_stages.hpp"
#include "synwave/kernels.hpp"
#include "synwave/ps_tables.hpp"
#include "synwave/sbr_encoder.hpp"

namespace synwave::encoder::ps {

// Parametric stereo (HE-AAC v2) for DAB+ at 48 kHz: the AAC core and SBR code one channel, a down-mix of the two, and this
// says for each of ten parameter bands how much louder one side is than the other (inter-channel intensity difference) and
// how alike they are (inter-channel coherence). Written from the syntax of ISO/IEC 14496-3; the estimates and the down-mix
// are our own. No phase parameters, no time-varying envelopes and no finer band resolution. Parts of the stereo image that a
// pair of numbers a band cannot say are lost, and two sides in opposite phase mostly cancel in the down-mix. HE-AAC v2 may be
// covered by patents: see docs/CODEC_STAGES.md.

constexpr std::size_t kParameterBands = 10;
constexpr unsigned kExtensionIdPs = 2;

// The values that the two quantisers stand for: intensity difference in dB (left over right), and coherence.
constexpr std::array<double, 15> kIidSteps = {-25, -18, -14, -10, -7, -4, -2, 0, 2, 4, 7, 10, 14, 18, 25};
constexpr std::array<double, 8> kIccSteps = {1.0, 0.937, 0.84118, 0.60092, 0.36764, 0.0, -0.589, -1.0};

struct Parameters {
    std::array<int, kParameterBands> iid{};  // -7 to 7
    std::array<int, kParameterBands> icc{};  // 0 to 7
};

template <std::size_t N>
inline int nearest_step(double value, const std::array<double, N>& steps) {
    std::size_t best = 0;
    for (std::size_t i = 1; i < N; ++i) {
        if (std::abs(steps[i] - value) < std::abs(steps[best] - value)) {
            best = i;
        }
    }
    return static_cast<int>(best);
}

// The parametric stereo data of one frame: header, one envelope, both sets of parameters coded along frequency.
inline aac::BitWriter data_of(const Parameters& p) {
    aac::BitWriter w;
    w.put(1, 1);  // enable_ps_header
    w.put(1, 1);  // enable_iid
    w.put(0, 3);  // iid_mode: ten bands, coarse steps
    w.put(1, 1);  // enable_icc
    w.put(0, 3);  // icc_mode: ten bands, mixing procedure A
    w.put(0, 1);  // enable_ext
    w.put(0, 1);  // frame_class: fixed borders
    w.put(1, 2);  // num_env_idx: one envelope
    w.put(0, 1);  // iid_dt: along frequency
    int previous = 0;
    for (const int value : p.iid) {
        const aac::tables::Code& code = tables::kIidCoarse[static_cast<std::size_t>(value - previous + 14)];
        w.put(code.bits, code.length);
        previous = value;
    }
    w.put(0, 1);  // icc_dt
    previous = 0;
    for (const int value : p.icc) {
        const aac::tables::Code& code = tables::kIcc[static_cast<std::size_t>(value - previous + 7)];
        w.put(code.bits, code.length);
        previous = value;
    }
    return w;
}

// The analysis of the two sides and the down-mix, frame by frame.
class Encoder {
public:
    Encoder() {
        for (std::size_t n = 0; n < kSpectrum; ++n) {
            window_[n] = 0.5 - 0.5 * std::cos(2.0 * sbr::kPiSbr * (static_cast<double>(n) + 0.5) / kSpectrum);
        }
    }

    // `pcm` holds sbr::kFrame frames of two channels, interleaved. `mono` receives sbr::kFrame samples, the down-mix; the
    // return value is the parameters of the frame that the decoder is about to play.
    Parameters process(const float* pcm, float* mono) {
        double left = 0.0;
        double right = 0.0;
        double sum = 0.0;
        for (unsigned c = 0; c < 2; ++c) {
            std::copy(history_[c].begin() + static_cast<std::ptrdiff_t>(sbr::kFrame), history_[c].end(), history_[c].begin());
        }
        for (std::size_t n = 0; n < sbr::kFrame; ++n) {
            std::array<float, 2> v{};
            for (unsigned c = 0; c < 2; ++c) {
                const float raw = pcm[2 * n + c];
                v[c] = std::isfinite(raw) ? std::clamp(raw, -1.0F, 1.0F) : 0.0F;
                history_[c][history_[c].size() - sbr::kFrame + n] = v[c];
            }
            left += static_cast<double>(v[0]) * v[0];
            right += static_cast<double>(v[1]) * v[1];
            const double m = 0.5 * (static_cast<double>(v[0]) + v[1]);
            sum += m * m;
            mono[n] = static_cast<float>(m);
        }
        // A decoder gives each side the level that the two had together: the down-mix must not lose what cancels in it.
        const double wanted = sum > 1e-12 ? std::clamp(std::sqrt((left + right) / (2.0 * sum)), 1.0, 2.0) : 1.0;
        const double to = 0.6 * gain_ + 0.4 * wanted;
        for (std::size_t n = 0; n < sbr::kFrame; ++n) {
            const double g = gain_ + (to - gain_) * static_cast<double>(n + 1) / sbr::kFrame;
            mono[n] = static_cast<float>(std::clamp(g * mono[n], -1.0, 1.0));
        }
        gain_ = to;
        return analyse();
    }

private:
    static constexpr std::size_t kSpectrum = sbr::kFrame;  // of the two lowest bands: 25 Hz a bin

    static constexpr std::size_t kBins = 16;  // fifteen of them used

    // The turning factors of the low bins, made once: all encoders of a program share them.
    struct Spectrum {
        std::vector<std::array<double, kBins>> re = std::vector<std::array<double, kBins>>(kSpectrum);
        std::vector<std::array<double, kBins>> im = std::vector<std::array<double, kBins>>(kSpectrum);
        Spectrum() {
            for (std::size_t bin = 1; bin <= 15; ++bin) {
                const std::complex<double> turn = std::polar(1.0, -2.0 * sbr::kPiSbr * static_cast<double>(bin) / kSpectrum);
                std::complex<double> at = 1.0;
                for (std::size_t n = 0; n < kSpectrum; ++n) {
                    re[n][bin - 1] = at.real();
                    im[n][bin - 1] = at.imag();
                    at *= turn;
                }
            }
        }
    };

    static const Spectrum& low_spectrum() {
        static const Spectrum all;
        return all;
    }

    struct Sums {
        double left = 0.0;
        double right = 0.0;
        double cross = 0.0;

        void add(const std::complex<double>& l, const std::complex<double>& r) {
            left += std::norm(l);
            right += std::norm(r);
            cross += l.real() * r.real() + l.imag() * r.imag();
        }
    };

    SYNWAVE_VECTOR Parameters analyse() const {
        std::array<Sums, kParameterBands> bands{};
        // The two lowest parameter bands lie inside one subband of the bank: they are read from a spectrum of the frame.
        const std::size_t end = history_[0].size() - sbr::kAnalysisLag;
        const std::size_t first = end - kSpectrum;
        // All fifteen bins (25 to 375 Hz) side by side, sample after sample.
        const Spectrum& spectrum = low_spectrum();
        std::array<std::array<double, kBins>, 4> x{};  // left re, left im, right re, right im
        for (std::size_t n = 0; n < kSpectrum; ++n) {
            const double l = window_[n] * history_[0][first + n];
            const double r = window_[n] * history_[1][first + n];
            kernels::add_scaled(x[0].data(), spectrum.re[n].data(), l, kBins);
            kernels::add_scaled(x[1].data(), spectrum.im[n].data(), l, kBins);
            kernels::add_scaled(x[2].data(), spectrum.re[n].data(), r, kBins);
            kernels::add_scaled(x[3].data(), spectrum.im[n].data(), r, kBins);
        }
        for (std::size_t bin = 1; bin <= 15; ++bin) {
            bands[bin <= 7 ? 0 : 1].add({x[0][bin - 1], x[1][bin - 1]}, {x[2][bin - 1], x[3][bin - 1]});
        }
        // The others from the subbands of 375 Hz that SBR uses, over the columns of the same frame.
        constexpr std::array<unsigned, 9> limits = {1, 2, 3, 5, 7, 9, 14, 23, 64};
        const std::size_t start = history_[0].size() - sbr::kFrame - sbr::kAnalysisLag - (sbr::kWindow / 2 - 32);
        for (std::size_t c = 0; c < sbr::kColumns; ++c) {
            const sbr::Analysis::Column l = bank_.column(history_[0].data() + start + 64 * c);
            const sbr::Analysis::Column r = bank_.column(history_[1].data() + start + 64 * c);
            for (std::size_t b = 0; b + 1 < limits.size(); ++b) {
                for (unsigned k = limits[b]; k < limits[b + 1]; ++k) {
                    bands[b + 2].add(l[k], r[k]);
                }
            }
        }
        Parameters out;
        for (std::size_t b = 0; b < kParameterBands; ++b) {
            const Sums& s = bands[b];
            const double floor = 1e-12;
            out.iid[b] = nearest_step(10.0 * std::log10((s.left + floor) / (s.right + floor)), kIidSteps) - 7;
            const double together = std::sqrt(s.left * s.right);
            // With one side silent the coherence says nothing: the sides are taken as alike.
            out.icc[b] = together > floor ? nearest_step(std::clamp(s.cross / together, -1.0, 1.0), kIccSteps) : 0;
        }
        return out;
    }

    sbr::Analysis bank_;
    std::array<double, kSpectrum> window_{};
    std::array<std::array<float, sbr::kHistory + sbr::kFrame>, 2> history_{};
    double gain_ = 1.0;
};

}  // namespace synwave::encoder::ps
