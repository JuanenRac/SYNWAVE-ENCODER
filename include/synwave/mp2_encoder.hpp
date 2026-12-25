// =============================================================================
// SYNWAVE - include/synwave/mp2_encoder.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "synwave/aac_stages.hpp"
#include "synwave/dab_mp2.hpp"
#include "synwave/kernels.hpp"
#include "synwave/mp2_window.hpp"

namespace synwave::encoder::mp2 {

// SYNWAVE's own MPEG Layer II encoder for classic DAB audio, written from ETSI TS 103 466: 48 kHz, or 24 kHz (from 48 kHz
// input, halved here), single channel, stereo, joint (intensity) stereo or dual channel, every bit rate of dab_mp2.hpp. A DAB audio frame has the CRC of the side
// information, the scale factor CRC of the frame that follows it (so a frame leaves one frame after its audio came in) and
// the programme associated data at its end. The allocation of the bits uses a simple masking model of our own, not one of
// the models of the standards. In joint stereo, the frames that cannot hide all the noise send the subbands from a bound up
// as one signal with a level for each side; the other frames stay plain stereo. In dual channel the two channels are two
// programmes and only share the bytes of the frame. Nothing here has been judged by listening.

namespace detail {

constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kGranules = 12;  // of three samples of each subband, in one frame
constexpr std::size_t kSubbandSamples = 36;
constexpr std::size_t kSubbands = 32;
constexpr std::size_t kSamples = kSubbandSamples * kSubbands;  // 1152 at the rate of the frame

// The quantisations of one subband (TS 103 466 tables 4 to 6): `bits` of the allocation field, and the number of steps of
// each of its values from 1 on.
struct Quantisers {
    unsigned bits = 0;
    std::vector<unsigned> steps;
};

inline Quantisers quantisers(unsigned sample_rate_hz, unsigned per_channel_kbps, std::size_t sb) {
    const auto powers = [](unsigned from, unsigned to) {  // 2^from - 1 to 2^to - 1
        std::vector<unsigned> out;
        for (unsigned n = from; n <= to; ++n) {
            out.push_back((1U << n) - 1U);
        }
        return out;
    };
    const auto joined = [](std::vector<unsigned> a, const std::vector<unsigned>& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    };
    if (sample_rate_hz == 24000) {
        if (sb < 4) {
            return {4, joined({3, 5, 7, 9}, powers(4, 14))};
        }
        if (sb < 11) {
            return {3, joined({3, 5, 9}, powers(4, 7))};
        }
        return sb < 30 ? Quantisers{2, {3, 5, 9}} : Quantisers{};
    }
    if (per_channel_kbps >= 56) {
        if (sb < 3) {
            return {4, joined({3}, powers(3, 16))};
        }
        if (sb < 11) {
            return {4, joined(joined({3, 5, 7, 9}, powers(4, 13)), {65535})};
        }
        if (sb < 23) {
            return {3, {3, 5, 7, 9, 15, 31, 65535}};
        }
        return sb < 27 ? Quantisers{2, {3, 5, 65535}} : Quantisers{};
    }
    if (sb < 2) {
        return {4, joined({3, 5, 9}, powers(4, 15))};
    }
    return sb < 8 ? Quantisers{3, joined({3, 5, 9}, powers(4, 7))} : Quantisers{};
}

inline bool grouped(unsigned steps) { return steps == 3 || steps == 5 || steps == 9; }

// Bits of one codeword: of three samples when grouped, of one otherwise (table 8).
inline unsigned code_bits(unsigned steps) {
    if (grouped(steps)) {
        return steps == 3 ? 5U : steps == 5 ? 7U : 10U;
    }
    unsigned n = 0;
    while ((1U << n) <= steps) {
        ++n;
    }
    return n;
}

inline std::size_t sample_bits(unsigned steps) {
    return (grouped(steps) ? kGranules : kSubbandSamples) * static_cast<std::size_t>(code_bits(steps));
}

// One sample, a fraction of its scale factor, to a number from 0 to steps - 1 (table 7; the most significant bit is already
// inverted).
inline unsigned quantise(double x, unsigned steps) {
    unsigned half = 1;
    while (half * 2 < steps) {
        half *= 2;
    }
    const double a = static_cast<double>(steps) / (2.0 * half);
    const double value = std::floor((a * x + a) * half);
    return static_cast<unsigned>(std::clamp(value, 0.0, static_cast<double>(steps - 1)));
}

inline double scale_factor(unsigned index) { return 2.0 * std::pow(2.0, -static_cast<double>(index) / 3.0); }

// The smallest scale factor (largest index) above `peak`.
inline unsigned scale_index(double peak) {
    unsigned index = 62;
    while (index > 0 && scale_factor(index) <= peak) {
        --index;
    }
    return index;
}

inline std::uint16_t crc16_bits(std::uint16_t crc, const std::vector<bool>& bits) {
    for (const bool bit : bits) {
        const bool feedback = ((crc & 0x8000U) != 0) != bit;
        crc = static_cast<std::uint16_t>(crc << 1);
        if (feedback) {
            crc = static_cast<std::uint16_t>(crc ^ 0x8005U);  // x16 + x15 + x2 + 1
        }
    }
    return crc;
}

inline std::uint8_t crc8_bits(const std::vector<bool>& bits) {
    std::uint8_t crc = 0;
    for (const bool bit : bits) {
        const bool feedback = ((crc & 0x80U) != 0) != bit;
        crc = static_cast<std::uint8_t>(crc << 1);
        if (feedback) {
            crc = static_cast<std::uint8_t>(crc ^ 0x1DU);  // x8 + x4 + x3 + x2 + 1
        }
    }
    return crc;
}

inline void push_bits(std::vector<bool>& to, unsigned value, unsigned count) {
    for (unsigned i = count; i-- > 0;) {
        to.push_back(((value >> i) & 1U) != 0);
    }
}

// The analysis filter bank of clause C.1: 32 new samples give one sample of each of the 32 subbands.
class Filterbank {
public:
    Filterbank() {
        for (std::size_t i = 0; i < kSubbands; ++i) {
            for (std::size_t k = 0; k < 64; ++k) {
                matrix_[k][i] = std::cos(static_cast<double>(2 * i + 1) * (static_cast<double>(k) - 16.0) * kPi / 64.0);
            }
        }
    }

    SYNWAVE_VECTOR void process(const float* in, std::array<double, kSubbands>& out) {
        std::copy_backward(x_.begin(), x_.end() - kSubbands, x_.end());
        for (std::size_t i = 0; i < kSubbands; ++i) {
            x_[kSubbands - 1 - i] = in[i];  // the newest first
        }
        std::array<double, 64> y{};
        // Blocks of 64 and the matrix by columns: the terms of every sum are added in the same order as one by one, and the
        // inner loops turn into vector instructions.
        for (std::size_t block = 0; block < x_.size(); block += 64) {
            for (std::size_t k = 0; k < 64; ++k) {
                y[k] += kAnalysisWindow[block + k] * x_[block + k];
            }
        }
        out.fill(0.0);
        for (std::size_t k = 0; k < 64; ++k) {
            kernels::add_scaled(out.data(), matrix_[k].data(), y[k], kSubbands);
        }
    }

private:
    std::array<double, 512> x_{};
    std::array<std::array<double, kSubbands>, 64> matrix_{};  // by columns
};

// Half band low-pass and 2:1 down-sampler for the 24 kHz frames: passes 11 kHz, stops above 13 kHz.
class Halver {
public:
    static constexpr std::size_t kTaps = 127;

    Halver() {
        double sum = 0.0;
        for (std::size_t n = 0; n < kTaps; ++n) {
            const double t = static_cast<double>(n) - (kTaps - 1) / 2.0;
            const double sinc = t == 0.0 ? 0.5 : std::sin(0.5 * kPi * t) / (kPi * t);
            const double x = 2.0 * static_cast<double>(n) / (kTaps - 1) - 1.0;
            h_[n] = sinc * (0.42 + 0.5 * std::cos(kPi * x) + 0.08 * std::cos(2.0 * kPi * x));
            sum += h_[n];
        }
        for (double& v : h_) {
            v /= sum;
        }
    }

    // `in` holds 2 * count samples, `out` receives count.
    void process(const std::vector<float>& in, std::vector<float>& out) {
        std::vector<float> line(held_.begin(), held_.end());
        line.insert(line.end(), in.begin(), in.end());
        out.resize(in.size() / 2);
        for (std::size_t n = 0; n < out.size(); ++n) {
            double sum = 0.0;
            for (std::size_t k = 0; k < kTaps; ++k) {
                sum += h_[k] * line[2 * n + k];
            }
            out[n] = static_cast<float>(sum);
        }
        std::copy(line.end() - static_cast<std::ptrdiff_t>(held_.size()), line.end(), held_.begin());
    }

private:
    std::array<double, kTaps> h_{};
    std::array<float, kTaps - 1> held_{};
};

// What the masking model needs that does not depend on the audio: how much each subband hides in each other one, as a part
// of its power, and the threshold in quiet of each. `tuned`: a steeper upward slope and more room under the signal.
struct Masking {
    std::array<std::array<double, kSubbands>, kSubbands> spread{};
    std::array<double, kSubbands> quiet{};  // as a power

    Masking(double width_hz, bool tuned) {
        std::array<double, kSubbands> bark{};
        for (std::size_t sb = 0; sb < kSubbands; ++sb) {
            const double hz = (static_cast<double>(sb) + 0.5) * width_hz;
            bark[sb] = 13.0 * std::atan(0.00076 * hz) + 3.5 * std::atan((hz / 7500.0) * (hz / 7500.0));
        }
        for (std::size_t sb = 0; sb < kSubbands; ++sb) {
            for (std::size_t other = 0; other < kSubbands; ++other) {
                const double distance = bark[sb] - bark[other];
                const double down = distance >= 0 ? (tuned ? 6.0 : 15.0) * distance : -30.0 * distance;
                spread[sb][other] = std::pow(10.0, -(down + (tuned ? 26.0 : 14.0)) / 10.0);
            }
            // The lowest threshold in quiet inside the subband.
            double lowest = 1e9;
            for (int step = 0; step < 8; ++step) {
                const double k = std::max((static_cast<double>(sb) + (step + 0.5) / 8.0) * width_hz, 20.0) / 1000.0;
                lowest = std::min(lowest, 3.64 * std::pow(k, -0.8) - 6.5 * std::exp(-0.6 * (k - 3.3) * (k - 3.3)) + 0.001 * k * k * k * k);
            }
            quiet[sb] = std::pow(10.0, (lowest - 12.0) / 10.0);
        }
    }
};

// How much of the signal of each subband has to stand above the noise, in dB: the level of the subband against what its
// neighbours and the threshold in quiet hide.
inline std::array<double, kSubbands> signal_to_mask(const std::array<double, kSubbands>& peak, const Masking& masking) {
    std::array<double, kSubbands> level{};
    std::array<double, kSubbands> power_of{};
    for (std::size_t sb = 0; sb < kSubbands; ++sb) {
        level[sb] = 20.0 * std::log10(peak[sb] * 32768.0 + 1e-9) - 10.0;  // dB SPL with full scale at about 80
        power_of[sb] = std::pow(10.0, level[sb] / 10.0);
    }
    std::array<double, kSubbands> out{};
    for (std::size_t sb = 0; sb < kSubbands; ++sb) {
        double power = 0.0;
        for (std::size_t other = 0; other < kSubbands; ++other) {
            power += power_of[other] * masking.spread[sb][other];
        }
        power += masking.quiet[sb];
        out[sb] = level[sb] - 10.0 * std::log10(power);
    }
    return out;
}

// Everything of one frame but the scale factor CRC, which belongs to the frame before.
struct Frame {
    std::array<std::array<std::array<double, kSubbandSamples>, kSubbands>, 2> samples{};
    std::array<std::array<unsigned, kSubbands>, 2> steps{};  // 0: nothing sent
    std::array<std::array<unsigned, kSubbands>, 2> allocation{};
    std::array<std::array<unsigned, kSubbands>, 2> scfsi{};
    std::array<std::array<std::array<unsigned, 3>, kSubbands>, 2> scf{};  // the index used by each third
    std::vector<std::uint8_t> pad;                                        // X-PAD, then F-PAD
    std::size_t bound = kSubbands;  // from here up one set of samples (joint stereo), held normalised in channel 0
};

// How many scale factors a subband sends.
inline std::size_t sent_count(unsigned scfsi) { return scfsi == 0 ? 3U : scfsi == 2 ? 1U : 2U; }

// The scale factors that the frame sends for one subband, in their order.
inline std::vector<unsigned> sent(const std::array<unsigned, 3>& scf, unsigned scfsi) {
    if (scfsi == 0) {
        return {scf[0], scf[1], scf[2]};
    }
    if (scfsi == 2) {
        return {scf[0]};
    }
    return {scf[0], scf[2]};
}

// Which scale factors to send: thirds that are alike share the larger one (the smaller index).
inline unsigned select(std::array<unsigned, 3>& scf) {
    const unsigned lowest = std::min({scf[0], scf[1], scf[2]});
    if (std::max({scf[0], scf[1], scf[2]}) - lowest <= 2) {
        scf = {lowest, lowest, lowest};
        return 2;
    }
    const auto near = [](unsigned a, unsigned b) { return (a > b ? a - b : b - a) <= 1; };
    if (near(scf[0], scf[1])) {
        scf[0] = scf[1] = std::min(scf[0], scf[1]);
        return 1;
    }
    if (near(scf[1], scf[2])) {
        scf[1] = scf[2] = std::min(scf[1], scf[2]);
        return 3;
    }
    return 0;
}

}  // namespace detail

class Encoder {
public:
    // An empty string on success.
    std::string configure(const Header& h, bool tuned = false) {
        std::string problem = validate(h);
        if (!problem.empty()) {
            return problem;
        }
        header_ = h;
        tuned_ = tuned && h.sample_rate_hz == 48000;  // not at 24 kHz: it loses tones there at 8 kbit/s
        channels_ = h.mode == Mode::SingleChannel ? 1 : 2;
        const unsigned each = h.bitrate_kbps / channels_;
        for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
            table_[sb] = detail::quantisers(h.sample_rate_hz, each, sb);
            for (std::size_t at = 0; at < table_[sb].steps.size(); ++at) {
                ratio_[sb][at + 1] = 20.0 * std::log10(static_cast<double>(table_[sb].steps[at])) + 1.5;
            }
        }
        masking_ = std::make_unique<detail::Masking>(h.sample_rate_hz / 64.0, tuned_);
        crc_words_ = h.sample_rate_hz == 24000 || each >= 56 ? 4 : 2;
        banks_ = std::make_unique<std::array<detail::Filterbank, 2>>();
        halvers_ = std::make_unique<std::array<detail::Halver, 2>>();
        held_ = std::make_unique<detail::Frame>();
        return std::string();
    }

    const Header& header() const { return header_; }
    unsigned channels() const { return channels_; }
    // Samples per channel at 48 kHz that one call takes: 1152 (24 ms), or 2304 (48 ms) for the 24 kHz frames.
    std::size_t input_samples() const { return header_.sample_rate_hz == 24000 ? 2 * detail::kSamples : detail::kSamples; }

    // Takes input_samples() frames of 48 kHz audio, interleaved, and the PAD of this audio (the X-PAD bytes in the order of
    // transmission followed by the two F-PAD bytes, or nothing). Gives the DAB audio frame of the audio of the call before,
    // of frame_bytes() bytes; the first one is silence. An empty string on success.
    std::string encode(const float* pcm, const std::vector<std::uint8_t>& pad, std::vector<std::uint8_t>& out) {
        if (!held_) {
            return "the Layer II encoder is not configured";
        }
        const std::size_t size = frame_bytes(header_);
        // header and CRC, allocation, the scale factor CRC and F-PAD must be left beside the X-PAD
        const std::size_t xpad = pad.size() > 2 ? pad.size() - 2 : 0;
        std::size_t allocation_bits = 0;
        for (const detail::Quantisers& q : table_) {
            allocation_bits += static_cast<std::size_t>(q.bits) * channels_;
        }
        if ((48 + allocation_bits + 7) / 8 + xpad + crc_words_ + 2 > size || (!pad.empty() && pad.size() < 2)) {
            return "the PAD does not fit in the Layer II frame";
        }
        auto next = std::make_unique<detail::Frame>();
        next->pad = pad;
        analyse(pcm, *next);
        const std::size_t room = size * 8 - 48 - (xpad + crc_words_ + 2) * 8;
        if (header_.mode != Mode::JointStereo) {
            allocate(*next, room - allocation_bits);
        } else {
            join_and_allocate(*next, room);
        }
        write(*held_, *next, out);
        held_ = std::move(next);
        return std::string();
    }

private:
    void analyse(const float* pcm, detail::Frame& f) {
        const std::size_t count = input_samples();
        for (unsigned c = 0; c < channels_; ++c) {
            std::vector<float> in(count);
            for (std::size_t n = 0; n < count; ++n) {
                const float v = pcm[n * channels_ + c];
                in[n] = std::isfinite(v) ? std::clamp(v, -1.0F, 1.0F) : 0.0F;
            }
            if (header_.sample_rate_hz == 24000) {
                std::vector<float> half;
                (*halvers_)[c].process(in, half);
                in = std::move(half);
            }
            std::array<double, detail::kSubbands> s{};
            for (std::size_t n = 0; n < detail::kSubbandSamples; ++n) {
                (*banks_)[c].process(in.data() + n * detail::kSubbands, s);
                for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
                    f.samples[c][sb][n] = s[sb];
                }
            }
        }
    }

    // Plain stereo when that hides all the noise; else intensity stereo from the highest bound that does, or from subband 4.
    void join_and_allocate(detail::Frame& f, std::size_t room) {
        const detail::Frame whole = f;
        for (const std::size_t bound : {detail::kSubbands, std::size_t{16}, std::size_t{12}, std::size_t{8}, std::size_t{4}}) {
            f = whole;
            std::size_t allocation_bits = 0;
            for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
                allocation_bits += static_cast<std::size_t>(table_[sb].bits) * (sb < bound ? 2U : 1U);
            }
            f.bound = bound;
            if (allocate(f, room - allocation_bits) <= 0.0 || bound == 4) {
                return;
            }
        }
    }

    // The sum of the two sides (their difference where they are opposite) as one normalised signal from the bound up, and for
    // each side the scale factors that give it back its level.
    void join(detail::Frame& f, std::array<std::array<std::array<unsigned, 3>, detail::kSubbands>, 2>& scf) const {
        for (std::size_t sb = f.bound; sb < detail::kSubbands; ++sb) {
            for (unsigned part = 0; part < 3; ++part) {
                double left = 0.0;
                double right = 0.0;
                double cross = 0.0;
                for (std::size_t n = 12 * part; n < 12 * part + 12; ++n) {
                    left += f.samples[0][sb][n] * f.samples[0][sb][n];
                    right += f.samples[1][sb][n] * f.samples[1][sb][n];
                    cross += f.samples[0][sb][n] * f.samples[1][sb][n];
                }
                const double sign = cross < 0.0 ? -1.0 : 1.0;
                std::array<double, 12> sum{};
                double peak = 1e-12;
                double energy = 1e-24;
                for (std::size_t n = 0; n < 12; ++n) {
                    sum[n] = 0.5 * (f.samples[0][sb][12 * part + n] + sign * f.samples[1][sb][12 * part + n]);
                    peak = std::max(peak, std::abs(sum[n]));
                    energy += sum[n] * sum[n];
                }
                for (std::size_t n = 0; n < 12; ++n) {
                    f.samples[0][sb][12 * part + n] = sum[n] / peak;
                }
                for (unsigned c = 0; c < 2; ++c) {
                    const double level = peak * std::sqrt((c == 0 ? left : right) / energy);
                    const double index = level > 0.0 ? std::floor(3.0 * std::log2(2.0 / level) + 0.5) : 62.0;
                    scf[c][sb][part] = static_cast<unsigned>(std::clamp(index, 0.0, 62.0));
                }
            }
        }
    }

    // Gives bits, one quantiser step up at a time, to the subband whose noise stands highest over its mask. Returns how far
    // over its mask the noise of the worst subband stays, in dB.
    double allocate(detail::Frame& f, std::size_t free_bits) {
        std::array<std::array<double, detail::kSubbands>, 2> needed{};
        std::array<std::array<std::array<unsigned, 3>, detail::kSubbands>, 2> scf{};
        std::array<std::array<unsigned, detail::kSubbands>, 2> select{};
        std::array<std::array<bool, detail::kSubbands>, 2> open{};
        for (unsigned c = 0; c < channels_; ++c) {
            std::array<double, detail::kSubbands> peak{};
            for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
                for (unsigned part = 0; part < 3; ++part) {
                    double top = 0.0;
                    for (std::size_t n = 12 * part; n < 12 * part + 12; ++n) {
                        top = std::max(top, std::abs(f.samples[c][sb][n]));
                    }
                    scf[c][sb][part] = detail::scale_index(top);
                    peak[sb] = std::max(peak[sb], top);
                }
                select[c][sb] = detail::select(scf[c][sb]);
                open[c][sb] = !table_[sb].steps.empty() && peak[sb] > 2e-5;
            }
            needed[c] = detail::signal_to_mask(peak, *masking_);
        }
        if (f.bound < detail::kSubbands) {
            join(f, scf);
            for (std::size_t sb = f.bound; sb < detail::kSubbands; ++sb) {
                for (unsigned c = 0; c < 2; ++c) {
                    select[c][sb] = detail::select(scf[c][sb]);
                }
                open[0][sb] = open[0][sb] || open[1][sb];
                open[1][sb] = false;  // one allocation: channel 0 speaks for both
                needed[0][sb] = std::max(needed[0][sb], needed[1][sb]);
            }
        }
        for (;;) {
            double worst = -1e9;
            int channel = -1;
            std::size_t band = 0;
            std::size_t cost = 0;
            for (unsigned c = 0; c < channels_; ++c) {
                for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
                    const unsigned at = f.allocation[c][sb];
                    if (!open[c][sb] || at >= table_[sb].steps.size()) {
                        continue;
                    }
                    const unsigned now = at == 0 ? 0 : table_[sb].steps[at - 1];
                    const double short_of = needed[c][sb] - ratio_[sb][at];
                    if (short_of <= worst) {
                        continue;
                    }
                    std::size_t more = detail::sample_bits(table_[sb].steps[at]);
                    if (at != 0) {
                        more -= detail::sample_bits(now);
                    } else {  // the scale factors of the side, or of both where they share the samples
                        more += 2 + 6 * detail::sent_count(select[c][sb]);
                        if (sb >= f.bound) {
                            more += 2 + 6 * detail::sent_count(select[1][sb]);
                        }
                    }
                    if (more <= free_bits) {
                        worst = short_of;
                        channel = static_cast<int>(c);
                        band = sb;
                        cost = more;
                    }
                }
            }
            if (channel < 0) {
                break;
            }
            const auto c = static_cast<std::size_t>(channel);
            f.steps[c][band] = table_[band].steps[f.allocation[c][band]];
            ++f.allocation[c][band];
            if (band >= f.bound) {
                f.steps[1][band] = f.steps[0][band];
                f.allocation[1][band] = f.allocation[0][band];
            }
            free_bits -= cost;
        }
        f.scf = scf;
        f.scfsi = select;
        double worst = -1e9;
        for (unsigned c = 0; c < channels_; ++c) {
            for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
                if (open[c][sb]) {
                    const unsigned at = f.allocation[c][sb];
                    const double now = at == 0 ? 0.0 : 20.0 * std::log10(static_cast<double>(table_[sb].steps[at - 1])) + 1.5;
                    worst = std::max(worst, needed[c][sb] - now);
                }
            }
        }
        return worst;
    }

    // The scale factor CRC words of a frame: the three most significant bits of the scale factors it sends, by groups.
    std::vector<std::uint8_t> scale_factor_crcs(const detail::Frame& f) const {
        const std::array<std::size_t, 5> limits = {0, 4, 8, 16, header_.sample_rate_hz == 24000 ? 30U : 27U};
        std::vector<std::uint8_t> out;
        for (unsigned group = 0; group < crc_words_; ++group) {
            std::vector<bool> bits;
            const std::size_t to = crc_words_ == 2 && group == 1 ? 8 : limits[group + 1];
            for (std::size_t sb = limits[group]; sb < to; ++sb) {
                for (unsigned c = 0; c < channels_; ++c) {
                    if (f.steps[c][sb] != 0) {
                        for (const unsigned index : detail::sent(f.scf[c][sb], f.scfsi[c][sb])) {
                            detail::push_bits(bits, index >> 3, 3);
                        }
                    }
                }
            }
            out.push_back(detail::crc8_bits(bits));
        }
        return out;
    }

    void write(const detail::Frame& f, const detail::Frame& next, std::vector<std::uint8_t>& out) const {
        const std::uint8_t third = static_cast<std::uint8_t>(bitrate_index(header_.sample_rate_hz, header_.bitrate_kbps) << 4 | 0x04);
        // A joint stereo frame without a bound is plain stereo; else the mode extension says the bound.
        const Mode mode = header_.mode == Mode::JointStereo && f.bound == detail::kSubbands ? Mode::Stereo : header_.mode;
        const unsigned extension = mode == Mode::JointStereo ? static_cast<unsigned>(f.bound / 4 - 1) : 0U;
        const std::uint8_t fourth = static_cast<std::uint8_t>(static_cast<unsigned>(mode) << 6 | extension << 4);
        std::vector<bool> side;
        for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
            for (unsigned c = 0; c < (sb < f.bound ? channels_ : 1U); ++c) {
                detail::push_bits(side, f.allocation[c][sb], table_[sb].bits);
            }
        }
        for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
            for (unsigned c = 0; c < channels_; ++c) {
                if (f.steps[c][sb] != 0) {
                    detail::push_bits(side, f.scfsi[c][sb], 2);
                }
            }
        }
        std::vector<bool> protected_bits;
        detail::push_bits(protected_bits, third, 8);
        detail::push_bits(protected_bits, fourth, 8);
        protected_bits.insert(protected_bits.end(), side.begin(), side.end());

        aac::BitWriter w;
        w.put(0xFF, 8);
        w.put(header_.sample_rate_hz == 48000 ? 0xFCU : 0xF4U, 8);
        w.put(third, 8);
        w.put(fourth, 8);
        w.put(detail::crc16_bits(0xFFFF, protected_bits), 16);
        for (const bool bit : side) {
            w.put(bit ? 1U : 0U, 1);
        }
        for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
            for (unsigned c = 0; c < channels_; ++c) {
                if (f.steps[c][sb] != 0) {
                    for (const unsigned index : detail::sent(f.scf[c][sb], f.scfsi[c][sb])) {
                        w.put(index, 6);
                    }
                }
            }
        }
        for (std::size_t gr = 0; gr < detail::kGranules; ++gr) {
            for (std::size_t sb = 0; sb < detail::kSubbands; ++sb) {
                for (unsigned c = 0; c < (sb < f.bound ? channels_ : 1U); ++c) {
                    const unsigned steps = f.steps[c][sb];
                    if (steps == 0) {
                        continue;
                    }
                    const double scale = sb < f.bound ? detail::scale_factor(f.scf[c][sb][gr / 4]) : 1.0;
                    std::array<unsigned, 3> q{};
                    for (std::size_t s = 0; s < 3; ++s) {
                        q[s] = detail::quantise(f.samples[c][sb][3 * gr + s] / scale, steps);
                    }
                    if (detail::grouped(steps)) {
                        w.put(q[0] + steps * q[1] + steps * steps * q[2], detail::code_bits(steps));
                    } else {
                        for (const unsigned v : q) {
                            w.put(v, detail::code_bits(steps));
                        }
                    }
                }
            }
        }

        out = w.bytes();
        out.resize(frame_bytes(header_), 0);
        // From the end: F-PAD, the scale factor CRC of the next frame (the last group first), X-PAD.
        const std::size_t xpad = f.pad.size() > 2 ? f.pad.size() - 2 : 0;
        const std::size_t end = out.size() - 2;
        if (!f.pad.empty()) {
            std::copy(f.pad.end() - 2, f.pad.end(), out.begin() + static_cast<std::ptrdiff_t>(end));
        }
        const std::vector<std::uint8_t> crcs = scale_factor_crcs(next);
        for (std::size_t i = 0; i < crcs.size(); ++i) {
            out[end - 1 - i] = crcs[i];
        }
        std::copy(f.pad.begin(), f.pad.begin() + static_cast<std::ptrdiff_t>(xpad),
                  out.begin() + static_cast<std::ptrdiff_t>(end - crcs.size() - xpad));
    }

    Header header_;
    bool tuned_ = false;
    unsigned channels_ = 2;
    unsigned crc_words_ = 4;
    std::array<detail::Quantisers, detail::kSubbands> table_{};
    std::array<std::array<double, 18>, detail::kSubbands> ratio_{};  // signal to noise of each allocation, dB
    std::unique_ptr<detail::Masking> masking_;
    std::unique_ptr<std::array<detail::Filterbank, 2>> banks_;
    std::unique_ptr<std::array<detail::Halver, 2>> halvers_;
    std::unique_ptr<detail::Frame> held_;  // the frame that waits for the scale factor CRC of the next one
};

}  // namespace synwave::encoder::mp2
