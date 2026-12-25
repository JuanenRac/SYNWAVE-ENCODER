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

#include "synwave/aac_filterbank.hpp"
#include "synwave/aac_stages.hpp"
#include "synwave/kernels.hpp"
#include "synwave/ps_tables.hpp"
#include "synwave/sbr_encoder.hpp"

namespace synwave::encoder::ps {

// Parametric stereo (HE-AAC v2) for DAB+ at 48 kHz: the AAC core and SBR code one channel, a down-mix of the two, and this
// says for each of ten parameter bands how much louder one side is than the other (inter-channel intensity difference) and
// how alike they are (inter-channel coherence). Written from the syntax of ISO/IEC 14496-3; the estimates and the down-mix
// are our own. The phases between the sides are sent only when asked for. No time-varying envelopes. Parts of the stereo
// image that a few numbers a band cannot say are lost, and with the plain down-mix two sides in opposite phase mostly cancel. HE-AAC v2 may be
// covered by patents: see docs/CODEC_STAGES.md.

constexpr std::size_t kParameterBands = 10;
constexpr std::size_t kFineParameterBands = 20;
constexpr std::size_t kPhaseBands = 11;  // the lowest of the twenty, the ones that carry a phase
constexpr unsigned kExtensionIdPs = 2;

// The values that the two quantisers stand for: intensity difference in dB (left over right), and coherence.
constexpr std::array<double, 15> kIidSteps = {-25, -18, -14, -10, -7, -4, -2, 0, 2, 4, 7, 10, 14, 18, 25};
constexpr std::array<double, 8> kIccSteps = {1.0, 0.937, 0.84118, 0.60092, 0.36764, 0.0, -0.589, -1.0};

struct Parameters {
    std::size_t bands = kParameterBands;         // 10 or 20
    std::array<int, kFineParameterBands> iid{};  // -7 to 7
    std::array<int, kFineParameterBands> icc{};  // 0 to 7
    bool phase = false;                          // with the two phases of each of kPhaseBands bands, twenty bands only
    std::array<int, kPhaseBands> ipd{};          // left against right, 0 to 7 in steps of 45 degrees
    std::array<int, kPhaseBands> opd{};          // left against the down-mix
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

// The parametric stereo data of one frame: header, one envelope, both sets of parameters coded along frequency. Without
// `with_header` the decoder keeps the settings of the header before.
inline aac::BitWriter data_of(const Parameters& p, bool with_header = true) {
    aac::BitWriter w;
    const bool phase = p.phase && p.bands == kFineParameterBands;
    w.put(with_header ? 1U : 0U, 1);  // enable_ps_header
    if (with_header) {
        w.put(1, 1);  // enable_iid
        const unsigned mode = p.bands == kFineParameterBands ? 1U : 0U;
        w.put(mode, 3);  // iid_mode: ten or twenty bands, coarse steps
        w.put(1, 1);     // enable_icc
        w.put(mode, 3);  // icc_mode: the same bands, mixing procedure A
        w.put(phase ? 1U : 0U, 1);  // enable_ext
    }
    w.put(0, 1);  // frame_class: fixed borders
    w.put(1, 2);  // num_env_idx: one envelope
    w.put(0, 1);  // iid_dt: along frequency
    int previous = 0;
    for (std::size_t b = 0; b < p.bands; ++b) {
        const int value = p.iid[b];
        const aac::tables::Code& code = tables::kIidCoarse[static_cast<std::size_t>(value - previous + 14)];
        w.put(code.bits, code.length);
        previous = value;
    }
    w.put(0, 1);  // icc_dt
    previous = 0;
    for (std::size_t b = 0; b < p.bands; ++b) {
        const int value = p.icc[b];
        const aac::tables::Code& code = tables::kIcc[static_cast<std::size_t>(value - previous + 7)];
        w.put(code.bits, code.length);
        previous = value;
    }
    if (phase) {
        // The extension with the phases: its id, the two runs along frequency (differences modulo eight) and a reserved bit,
        // in a whole number of bytes whose count goes first.
        aac::BitWriter e;
        e.put(0, 2);  // ps_extension_id: the phases
        e.put(1, 1);  // enable_ipdopd
        for (const auto* values : {&p.ipd, &p.opd}) {
            e.put(0, 1);  // along frequency
            int last = 0;
            for (const int value : *values) {
                const auto delta = static_cast<std::size_t>((value - last + 8) % 8);
                const aac::tables::Code& code = values == &p.ipd ? tables::kIpd[delta] : tables::kOpd[delta];
                e.put(code.bits, code.length);
                last = value;
            }
        }
        e.put(0, 1);  // reserved_ps
        const std::size_t bytes = (e.bits() + 7) / 8;
        if (bytes < 15) {
            w.put(static_cast<unsigned>(bytes), 4);
        } else {
            w.put(15, 4);
            w.put(static_cast<unsigned>(bytes - 15), 8);
        }
        sbr::detail::append(w, e);
        for (std::size_t left = bytes * 8 - e.bits(); left > 0; --left) {
            w.put(0, 1);
        }
    }
    return w;
}

// The analysis of the two sides and the down-mix, frame by frame.
class Encoder {
public:
    // `bands` is 10 or 20: the finer grid follows the image more closely and takes about twice the bits. `aligned` false: the
    // plain mean of the two sides as the down-mix, raised to their power as a whole, and no delay. `phase`: the phases
    // between the sides too, which needs the twenty bands and the aligned down-mix and takes both.
    explicit Encoder(std::size_t bands = kParameterBands, bool aligned = false, bool phase = false)
        : bands_(phase || bands == kFineParameterBands ? kFineParameterBands : kParameterBands), aligned_(aligned || phase),
          phase_(phase) {
        for (std::size_t n = 0; n < kSpectrum; ++n) {
            window_[n] = 0.5 - 0.5 * std::cos(2.0 * sbr::kPiSbr * (static_cast<double>(n) + 0.5) / kSpectrum);
        }
    }

    // `pcm` holds sbr::kFrame frames of two channels, interleaved. `mono` receives sbr::kFrame samples, the down-mix; the
    // return value is the parameters of the frame that the decoder is about to play.
    Parameters process(const float* pcm, float* mono) {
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
        }
        if (aligned_) {
            downmix(mono);
        } else {
            plain_downmix(mono);
        }
        return analyse();
    }

    // How many samples later than its input the down-mix comes out.
    static constexpr std::size_t kDelay = 512;

private:
    static constexpr std::size_t kBlock = 2 * kDelay;  // of the down-mix: half of it overlaps the next one

    void plain_downmix(float* mono) {
        double left = 0.0;
        double right = 0.0;
        double sum = 0.0;
        const std::size_t first = history_[0].size() - sbr::kFrame;
        for (std::size_t n = 0; n < sbr::kFrame; ++n) {
            const float l = history_[0][first + n];
            const float r = history_[1][first + n];
            left += static_cast<double>(l) * l;
            right += static_cast<double>(r) * r;
            const double m = 0.5 * (static_cast<double>(l) + r);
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
    }

    // The down-mix, block by block in the frequency domain: each bin gets the mean of the power of the two sides and the phase
    // of their sum, helped by the louder side. Sides in opposite or shifted phase then keep their level, which the plain mean
    // of the two loses (the decoder can only share out what the down-mix holds).
    void downmix(float* mono) {
        static const Block block;
        std::array<std::array<double, kBlock>, 4> in;
        std::array<std::array<double, kBlock>, 2> out;
        std::size_t done = 0;
        while (done < sbr::kFrame) {
            // The newest samples of the frame fill the second half of the block.
            const std::size_t take = std::min(kDelay - filled_, sbr::kFrame - done);
            const std::size_t first = history_[0].size() - sbr::kFrame + done;
            for (unsigned c = 0; c < 2; ++c) {
                std::copy_n(history_[c].begin() + static_cast<std::ptrdiff_t>(first), take,
                            pending_[c].begin() + static_cast<std::ptrdiff_t>(kDelay + filled_));
            }
            for (std::size_t n = 0; n < take; ++n) {
                mono[done + n] = static_cast<float>(std::clamp(ready_[filled_ + n], -1.0, 1.0));
            }
            done += take;
            filled_ += take;
            if (filled_ < kDelay) {
                break;
            }
            filled_ = 0;
            // Left and right as the real and imaginary parts of one transform.
            for (std::size_t n = 0; n < kBlock; ++n) {
                in[0][n] = block.window[n] * pending_[0][n];
                in[1][n] = block.window[n] * pending_[1][n];
            }
            block.fft(in[0].data(), in[1].data(), out[0].data(), out[1].data());
            for (std::size_t k = 0; k <= kDelay; ++k) {
                const std::size_t back = (kBlock - k) % kBlock;
                const std::complex<double> l{0.5 * (out[0][k] + out[0][back]), 0.5 * (out[1][k] - out[1][back])};
                const std::complex<double> r{0.5 * (out[1][k] + out[1][back]), -0.5 * (out[0][k] - out[0][back])};
                const double power = 0.5 * (std::norm(l) + std::norm(r));
                const std::complex<double> aim = l + r + 0.5 * (std::norm(r) > std::norm(l) ? r : l);
                const double size = std::abs(aim);
                const std::complex<double> m = size > 0.0 ? aim * (std::sqrt(power) / size) : std::complex<double>{};
                // Conjugated, so that the same transform brings it back.
                in[2][k] = m.real();
                in[3][k] = -m.imag();
                in[2][back] = m.real();
                in[3][back] = m.imag();
            }
            in[3][0] = 0.0;
            in[3][kDelay] = 0.0;
            block.fft(in[2].data(), in[3].data(), out[0].data(), out[1].data());
            for (std::size_t n = 0; n < kDelay; ++n) {
                ready_[n] = tail_[n] + block.window[n] * out[0][n] / kBlock;
                tail_[n] = block.window[kDelay + n] * out[0][kDelay + n] / kBlock;
            }
            for (unsigned c = 0; c < 2; ++c) {
                std::copy_n(pending_[c].begin() + static_cast<std::ptrdiff_t>(kDelay), kDelay, pending_[c].begin());
            }
        }
    }

    struct Block {
        std::array<double, kBlock> window{};  // the square root of a Hann window: applied twice, the halves add up to one
        aac::detail::Fft fft{kBlock};
        Block() {
            for (std::size_t n = 0; n < kBlock; ++n) {
                window[n] = std::sin(sbr::kPiSbr * (static_cast<double>(n) + 0.5) / kBlock);
            }
        }
    };

    static constexpr std::size_t kSpectrum = sbr::kFrame;  // of the two lowest bands: 25 Hz a bin

    static constexpr std::size_t kBins = 48;  // forty five of them used

    // The turning factors of the low bins, made once: all encoders of a program share them.
    struct Spectrum {
        std::vector<std::array<double, kBins>> re = std::vector<std::array<double, kBins>>(kSpectrum);
        std::vector<std::array<double, kBins>> im = std::vector<std::array<double, kBins>>(kSpectrum);
        Spectrum() {
            for (std::size_t bin = 1; bin < kBins; ++bin) {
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
        double cross = 0.0;    // real part of left times conjugate of right
        double turned = 0.0;  // and imaginary part

        void add(const std::complex<double>& l, const std::complex<double>& r) {
            left += std::norm(l);
            right += std::norm(r);
            cross += l.real() * r.real() + l.imag() * r.imag();
            turned += l.imag() * r.real() - l.real() * r.imag();
        }
    };

    SYNWAVE_VECTOR Parameters analyse() const {
        std::array<Sums, kFineParameterBands> fine{};
        // The eight lowest of twenty bands lie inside the three lowest subbands of the bank: they are read from a spectrum of
        // the frame, 25 Hz a bin.
        // The down-mix is kDelay samples behind the input: what the decoder plays then is that much older here.
        const std::size_t end = history_[0].size() - sbr::kAnalysisLag - (aligned_ ? kDelay : 0);
        const std::size_t first = end - kSpectrum;
        // All bins up to 1125 Hz side by side, sample after sample.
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
        constexpr std::array<std::size_t, 9> edges = {1, 4, 8, 11, 16, 23, 31, 38, 46};  // bins
        // The plain analysis (not `aligned`) reads only the two lowest of ten bands here, and the next two from the bank.
        for (std::size_t b = 0; b < (aligned_ ? 8U : 4U); ++b) {
            for (std::size_t bin = edges[b]; bin < edges[b + 1]; ++bin) {
                fine[b].add({x[0][bin - 1], x[1][bin - 1]}, {x[2][bin - 1], x[3][bin - 1]});
            }
        }
        // The others from the subbands of 375 Hz that SBR uses, over the columns of the same frame.
        constexpr std::array<unsigned, 13> limits = {3, 4, 5, 6, 7, 8, 9, 11, 14, 18, 23, 35, 64};
        const std::size_t start = end - sbr::kFrame - (sbr::kWindow / 2 - 32);
        for (std::size_t c = 0; c < sbr::kColumns; ++c) {
            const sbr::Analysis::Column l = bank_.column(history_[0].data() + start + 64 * c);
            const sbr::Analysis::Column r = bank_.column(history_[1].data() + start + 64 * c);
            if (!aligned_) {
                fine[4].add(l[1], r[1]);
                fine[6].add(l[2], r[2]);
            }
            for (std::size_t b = 0; b + 1 < limits.size(); ++b) {
                for (unsigned k = limits[b]; k < limits[b + 1]; ++k) {
                    fine[b + 8].add(l[k], r[k]);
                }
            }
        }
        // Ten bands are the twenty taken in pairs.
        if (bands_ == kParameterBands) {
            for (std::size_t b = 0; b < kParameterBands; ++b) {
                Sums pair = fine[2 * b];
                pair.left += fine[2 * b + 1].left;
                pair.right += fine[2 * b + 1].right;
                pair.cross += fine[2 * b + 1].cross;
                pair.turned += fine[2 * b + 1].turned;
                fine[b] = pair;
            }
        }
        Parameters out;
        out.bands = bands_;
        out.phase = phase_;
        for (std::size_t b = 0; b < bands_; ++b) {
            const Sums& s = fine[b];
            const double floor = 1e-12;
            out.iid[b] = nearest_step(10.0 * std::log10((s.left + floor) / (s.right + floor)), kIidSteps) - 7;
            const double together = std::sqrt(s.left * s.right);
            double alike = together > floor ? s.cross / together : 1.0;
            // Where the sides are alike but for a phase, the phase is said and the coherence is that of the sizes.
            if (phase_ && b < kPhaseBands && together > floor && std::hypot(s.cross, s.turned) > 0.5 * together) {
                out.ipd[b] = phase_step(std::atan2(s.turned, s.cross));
                if (out.ipd[b] != 0) {
                    alike = std::hypot(s.cross, s.turned) / together;
                    // Left against the down-mix, which is left plus right plus half of the louder one (downmix()).
                    const double own = s.left >= s.right ? 1.5 : 1.0;
                    const double other = s.left >= s.right ? 1.0 : 1.5;
                    out.opd[b] = phase_step(std::atan2(other * s.turned, own * s.left + other * s.cross));
                }
            }
            // With one side silent the coherence says nothing: the sides are taken as alike.
            out.icc[b] = together > floor ? nearest_step(std::clamp(alike, -1.0, 1.0), kIccSteps) : 0;
        }
        if (phase_) {
            spread_phases(fine, out);
        }
        return out;
    }

    // The bank of a decoder is not sharp: what is in one band is partly turned by the phases of its neighbours. A band that
    // holds next to nothing of its own therefore takes the phases of the nearest band that does (30 dB under the loudest).
    static void spread_phases(const std::array<Sums, kFineParameterBands>& sums, Parameters& out) {
        double loudest = 0.0;
        for (std::size_t b = 0; b < kPhaseBands; ++b) {
            loudest = std::max(loudest, sums[b].left + sums[b].right);
        }
        std::array<bool, kPhaseBands> heard{};
        for (std::size_t b = 0; b < kPhaseBands; ++b) {
            heard[b] = sums[b].left + sums[b].right > 1e-3 * loudest;
        }
        const std::array<int, kPhaseBands> ipd = out.ipd;
        const std::array<int, kPhaseBands> opd = out.opd;
        for (std::size_t b = 0; b < kPhaseBands; ++b) {
            for (std::size_t away = 1; !heard[b] && away < kPhaseBands; ++away) {
                const std::size_t from = b >= away && heard[b - away] ? b - away : b + away;
                if (from < kPhaseBands && heard[from]) {
                    out.ipd[b] = ipd[from];
                    out.opd[b] = opd[from];
                    break;
                }
            }
        }
    }

    // The nearest of the eight phases, steps of 45 degrees.
    static int phase_step(double angle) { return static_cast<int>(std::lround(angle / (sbr::kPiSbr / 4.0)) + 8) % 8; }

    std::size_t bands_;
    sbr::Analysis bank_;
    std::array<double, kSpectrum> window_{};
    std::array<std::array<float, sbr::kHistory + sbr::kFrame + kDelay>, 2> history_{};
    std::array<std::array<double, kBlock>, 2> pending_{};
    std::array<double, kDelay> ready_{};
    std::array<double, kDelay> tail_{};
    std::size_t filled_ = 0;
    bool aligned_;
    bool phase_;
    double gain_ = 1.0;
};

}  // namespace synwave::encoder::ps
