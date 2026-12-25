// =============================================================================
// SYNWAVE - include/synwave/sbr_encoder.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "synwave/aac_stages.hpp"
#include "synwave/coding_tools.hpp"
#include "synwave/kernels.hpp"
#include "synwave/sbr_tables.hpp"

namespace synwave::encoder::sbr {

// Spectral band replication (HE-AAC) for DAB+ at 48 kHz: the AAC core codes the audio below the crossover at 24 kHz, and this
// describes the band above it, one SBR frame for each access unit, in a fill element after the channel element. The decoder
// rebuilds the high band from the low one and gives it the energy and the amount of noise written here. Written from the
// syntax of ISO/IEC 14496-3; the analysis bank and the estimates are our own. Added sinusoids, a time grid that follows an
// attack and the coupling of two channels are in CodingTools, each off unless asked for; parametric stereo is in
// ps_encoder.hpp. HE-AAC may be covered by patents: see docs/CODEC_STAGES.md.

constexpr std::size_t kBands = 64;               // of the analysis bank, 375 Hz each
constexpr std::size_t kColumns = 30;             // of one frame: 15 time slots of 2
constexpr std::size_t kSlots = 15;               // time slots of a frame of 960 core samples
constexpr std::size_t kFrame = 1920;             // input samples of one frame at 48 kHz
constexpr std::size_t kCoreFrame = 960;          // and of the core at 24 kHz
constexpr std::size_t kWindow = 640;             // taps of the analysis prototype
constexpr unsigned kExtSbrData = 0xD;            // extension_type of the fill element
constexpr unsigned kIdFill = 6;
constexpr double kPiSbr = 3.14159265358979323846;

// How late the envelopes are taken, in input samples: as late as the low band comes out of the core and a decoder.
constexpr std::size_t kAnalysisLag = 4224;
constexpr std::size_t kHistory = kAnalysisLag + kWindow;

// The frequency band tables that the header of the SBR data stands for (ISO/IEC 14496-3, SBR frequency band tables), for an
// output rate of 48 kHz with the default scale (10 bands an octave, warped above an octave and a quarter) and no crossover
// band.
struct Bands {
    std::vector<unsigned> high;   // limits in subbands, the first is the crossover
    std::vector<unsigned> low;    // every other one
    std::vector<unsigned> noise;  // of the noise floors
};

struct Header {
    unsigned start_freq = 8;
    unsigned stop_freq = 9;
};

namespace detail {

inline long nearest(double v) { return static_cast<long>(std::floor(v + 0.5)); }

// The widths of `count` bands spaced evenly on a logarithmic scale from `from` to `to`.
inline std::vector<long> widths(long from, long to, long count) {
    std::vector<long> out;
    for (long i = 0; i < count; ++i) {
        const double ratio = static_cast<double>(to) / static_cast<double>(from);
        out.push_back(nearest(static_cast<double>(from) * std::pow(ratio, static_cast<double>(i + 1) / static_cast<double>(count))) -
                      nearest(static_cast<double>(from) * std::pow(ratio, static_cast<double>(i) / static_cast<double>(count))));
    }
    return out;
}

}  // namespace detail

inline Bands bands(const Header& header, unsigned rate = 48000) {
    constexpr std::array<int, 16> offset48 = {-4, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16, 20};
    constexpr std::array<int, 16> offset32 = {-6, -4, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13, 16};
    const std::array<int, 16>& offset = rate == 32000 ? offset32 : offset48;
    const long kStartMin = rate == 32000 ? 16 : 11;  // 4000 * 128 / rate
    const long kStopMin = rate == 32000 ? 32 : 21;   // 8000 * 128 / rate
    const long k0 = kStartMin + offset[header.start_freq & 15U];
    std::vector<long> stops = detail::widths(kStopMin, 64, 13);
    std::sort(stops.begin(), stops.end());
    long k2 = kStopMin;
    for (unsigned i = 0; i < std::min(header.stop_freq, 13U); ++i) {
        k2 += stops[i];
    }
    k2 = std::min<long>(header.stop_freq == 14 ? 2 * k0 : header.stop_freq == 15 ? 3 * k0 : k2, 64);

    const bool two = static_cast<double>(k2) / static_cast<double>(k0) > 2.2449;
    const long k1 = two ? 2 * k0 : k2;
    std::vector<long> first = detail::widths(k0, k1, 2 * detail::nearest(10.0 * std::log2(static_cast<double>(k1) / static_cast<double>(k0)) / 2.0));
    std::sort(first.begin(), first.end());
    std::vector<unsigned> master = {static_cast<unsigned>(k0)};
    for (const long w : first) {
        master.push_back(master.back() + static_cast<unsigned>(w));
    }
    if (two) {
        std::vector<long> second = detail::widths(k1, k2, 2 * detail::nearest(10.0 * std::log2(static_cast<double>(k2) / static_cast<double>(k1)) / 2.6));
        std::sort(second.begin(), second.end());
        if (!second.empty() && !first.empty() && second.front() < first.back()) {
            const long change = std::min(first.back() - second.front(), (second.back() - second.front()) / 2);
            second.front() += change;
            second.back() -= change;
            std::sort(second.begin(), second.end());
        }
        for (const long w : second) {
            master.push_back(master.back() + static_cast<unsigned>(w));
        }
    }

    Bands out;
    out.high = master;
    const std::size_t high = master.size() - 1;
    const std::size_t low = high / 2 + (high & 1U);
    out.low.push_back(master.front());
    for (std::size_t k = 1; k <= low; ++k) {
        out.low.push_back(master[2 * k - (high & 1U)]);
    }
    // two noise bands an octave
    const long noise = std::max<long>(1, detail::nearest(2.0 * std::log2(static_cast<double>(k2) / static_cast<double>(k0))));
    std::size_t at = 0;
    out.noise.push_back(out.low.front());
    for (long k = 1; k <= noise; ++k) {
        at += (low - at) / static_cast<std::size_t>(noise + 1 - k);
        out.noise.push_back(out.low[at]);
    }
    return out;
}

// The range of the high band for a bit rate: a lower crossover and a narrower top when there are few bytes. A decoder leaves
// the top empty when the last copy of the low band would be under three subbands wide, so these five were checked with one
// (tools/sbr_check.py): each is filled to its top.
inline Header header_for(unsigned channels, unsigned bitrate_kbps, unsigned rate = 48000, bool improved = true) {
    const unsigned each = bitrate_kbps / std::max(channels, 1U);
    if (rate == 32000) {
        return each >= 32 ? Header{10, 9} : each >= 20 ? Header{8, 8} : Header{6, 7};
    }
    if (each >= 40) {
        return {12, 10};  // 8.25 kHz
    }
    if (each >= 32) {
        return {11, 8};  // 7.5 kHz
    }
    if (each >= 24) {
        return improved ? Header{8, 9} : Header{10, 9};  // 6 or 6.75 kHz: the second model hands more to SBR
    }
    if (each >= 16) {
        return {9, 8};  // 6.4 kHz
    }
    return {7, 6};  // 5.6 kHz
}

// The crossover in Hz: the top of the audio of the core.
inline double crossover_hz(const Header& header, unsigned rate = 48000) { return rate / 128.0 * bands(header, rate).high.front(); }

// Half band low-pass and the 2:1 down-sampler of the core: 1920 samples at 48 kHz to 960 at 24 kHz. Passes 11 kHz, stops
// above 13 kHz; the crossover of the core is below that.
class Downsampler {
public:
    static constexpr std::size_t kTaps = 127;

    Downsampler() {
        double sum = 0.0;
        for (std::size_t n = 0; n < kTaps; ++n) {
            const double t = static_cast<double>(n) - (kTaps - 1) / 2.0;
            const double sinc = t == 0.0 ? 0.5 : std::sin(0.5 * kPiSbr * t) / (kPiSbr * t);
            const double x = 2.0 * static_cast<double>(n) / (kTaps - 1) - 1.0;
            const double window = 0.42 + 0.5 * std::cos(kPiSbr * x) + 0.08 * std::cos(2.0 * kPiSbr * x);  // Blackman
            h_[n] = sinc * window;
            sum += h_[n];
        }
        for (double& v : h_) {
            v /= sum;
        }
    }

    // `in` holds kFrame samples, `out` receives kCoreFrame.
    SYNWAVE_VECTOR void process(const float* in, float* out) {
        std::copy(held_.begin(), held_.end(), line_.begin());
        std::copy(in, in + kFrame, line_.begin() + static_cast<std::ptrdiff_t>(held_.size()));
        // The even and the odd samples apart: each tap then adds a run of neighbours, which vectorises. The taps are added in
        // their order for every output sample.
        constexpr std::size_t kHalf = (kFrame + kTaps - 1) / 2;
        std::array<std::array<double, kHalf>, 2> side;
        for (std::size_t i = 0; i < kHalf; ++i) {
            side[0][i] = line_[2 * i];
            side[1][i] = line_[2 * i + 1];
        }
        std::array<double, kCoreFrame> sum{};
        for (std::size_t k = 0; k < kTaps; ++k) {
            // Every other tap of a half band filter is zero (1e-17 as computed, far below what the output can show).
            if (std::abs(h_[k]) < 1e-12) {
                continue;
            }
            kernels::add_scaled(sum.data(), side[k % 2].data() + k / 2, h_[k], kCoreFrame);
        }
        for (std::size_t n = 0; n < kCoreFrame; ++n) {
            out[n] = static_cast<float>(sum[n]);
        }
        std::copy(line_.end() - static_cast<std::ptrdiff_t>(held_.size()), line_.end(), held_.begin());
    }

private:
    std::array<double, kTaps> h_{};
    std::array<float, kTaps - 1> held_{};
    std::array<float, kFrame + kTaps - 1> line_{};
};

// Our own complex analysis bank of 64 subbands with a hop of 64 samples: a Kaiser windowed sinc of 640 taps, normalised to a
// gain of one at the centre of a subband, modulated to the centres. The modulation is a transform of 64 points. Its energies
// are put on the scale of a decoder by one constant.
class Analysis {
public:
    using Column = std::array<std::complex<double>, kBands>;

    Analysis() = default;

    // The subbands of the 640 samples at `x`: the sum over the 128 folded values f of f[m] e^(-i pi (k + 1/2) (m - c) / 64),
    // c the middle of the window.
    SYNWAVE_VECTOR Column column(const float* x) const {
        const Shared& t = shared();
        std::array<double, 128> folded{};
        std::array<double, kWindow> v;
        for (std::size_t n = 0; n < kWindow; ++n) {
            v[n] = t.h[n] * x[n];
        }
        for (std::size_t block = 0; block < kWindow / 128; ++block) {
            kernels::add_scaled(folded.data(), v.data() + 128 * block, block % 2 == 0 ? 1.0 : -1.0, 128);
        }
        // The 128 real values as 64 complex ones: their transform gives the even subbands of the sum over 128, and the odd
        // ones are the conjugates of even ones further up.
        std::array<std::array<double, 64>, 4> z;
        for (std::size_t n = 0; n < 64; ++n) {
            const std::size_t from = t.order[n];
            const double re = folded[from];
            const double im = -folded[from + 64];
            z[0][n] = re * t.pre_re[from] - im * t.pre_im[from];
            z[1][n] = re * t.pre_im[from] + im * t.pre_re[from];
        }
        // The first two stages in one pass: their factors are 1 and -i.
        for (std::size_t n = 0; n < 64; n += 4) {
            const double a_re = z[0][n] + z[0][n + 1];
            const double a_im = z[1][n] + z[1][n + 1];
            const double b_re = z[0][n] - z[0][n + 1];
            const double b_im = z[1][n] - z[1][n + 1];
            const double c_re = z[0][n + 2] + z[0][n + 3];
            const double c_im = z[1][n + 2] + z[1][n + 3];
            const double d_re = z[0][n + 2] - z[0][n + 3];
            const double d_im = z[1][n + 2] - z[1][n + 3];
            z[2][n] = a_re + c_re;
            z[3][n] = a_im + c_im;
            z[2][n + 1] = b_re + d_im;
            z[3][n + 1] = b_im - d_re;
            z[2][n + 2] = a_re - c_re;
            z[3][n + 2] = a_im - c_im;
            z[2][n + 3] = b_re - d_im;
            z[3][n + 3] = b_im + d_re;
        }
        std::size_t at = 6;
        unsigned in = 2;
        for (std::size_t part = 4; part < 64; part *= 2, in ^= 2U) {
            for (std::size_t block = 0; block < 64; block += 2 * part) {
                kernels::butterflies(z[in].data() + block, z[in + 1].data() + block, t.w_re.data() + at, t.w_im.data() + at,
                                     z[in ^ 2U].data() + block, z[(in ^ 2U) + 1].data() + block, part);
            }
            at += 2 * part;
        }
        Column out;
        for (std::size_t k = 0; k < kBands; ++k) {
            const std::size_t j = k % 2 == 0 ? k / 2 : (127 - k) / 2;
            const double re = z[in][j];
            const double im = k % 2 == 0 ? z[in + 1][j] : -z[in + 1][j];
            out[k] = {re * t.post_re[k] - im * t.post_im[k], re * t.post_im[k] + im * t.post_re[k]};
        }
        return out;
    }

    // From |column|^2 to the energy of a decoder, for noise at full scale 1.0.
    double decoder_scale() const {
        constexpr double full = 64.0 * 32768.0;
        return full * full / (64.0 * shared().square);
    }

    // How well two columns of white noise predict the third, as the part that stays: the bank overlaps, so noise is not
    // entirely new from one column to the next.
    double noise_residual() const {
        double r1 = 0.0;
        double r2 = 0.0;
        const Shared& t = shared();
        for (std::size_t n = 0; n + 64 < kWindow; ++n) {
            r1 += t.h[n] * t.h[n + 64];
        }
        for (std::size_t n = 0; n + 128 < kWindow; ++n) {
            r2 += t.h[n] * t.h[n + 128];
        }
        const double a = r1 / t.square;
        const double b = r2 / t.square;
        const double d = 1.0 - a * a;
        const double p1 = a * (1.0 - b) / d;
        const double p2 = (b - a * a) / d;
        return 1.0 - p1 * a - p2 * b;
    }

private:
    // The prototype and the factors of the transform, made once: all encoders of a program share them.
    struct Shared {
        std::array<double, kWindow> h{};
        double square = 0.0;
        std::array<std::size_t, 64> order{};  // of the inputs of the transform
        std::array<double, 64> pre_re{};
        std::array<double, 64> pre_im{};
        std::array<double, 126> w_re{};  // of the six stages, one after the other
        std::array<double, 126> w_im{};
        std::array<double, kBands> post_re{};
        std::array<double, kBands> post_im{};

        Shared() {
            double sum = 0.0;
            for (std::size_t n = 0; n < kWindow; ++n) {
                const double t = static_cast<double>(n) - (kWindow - 1) / 2.0;
                const double sinc = std::sin(kPiSbr * t / 128.0) / (kPiSbr * t);
                const double x = 2.0 * static_cast<double>(n) / (kWindow - 1) - 1.0;
                h[n] = sinc * bessel(8.0 * std::sqrt(std::max(0.0, 1.0 - x * x))) / bessel(8.0);
                sum += h[n];
            }
            for (double& v : h) {
                v /= sum;
                square += v * v;
            }
            for (std::size_t n = 0; n < 64; ++n) {
                std::size_t reversed = 0;
                for (std::size_t bit = 0; bit < 6; ++bit) {
                    reversed |= ((n >> bit) & 1U) << (5 - bit);
                }
                order[n] = reversed;
                pre_re[n] = std::cos(-kPiSbr * static_cast<double>(n) / 128.0);
                pre_im[n] = std::sin(-kPiSbr * static_cast<double>(n) / 128.0);
            }
            std::size_t at = 0;
            for (std::size_t part = 1; part < 64; part *= 2) {
                for (std::size_t k = 0; k < 2 * part; ++k, ++at) {
                    const double phase = -kPiSbr * static_cast<double>(k) / static_cast<double>(part);
                    w_re[at] = std::cos(phase);
                    w_im[at] = std::sin(phase);
                }
            }
            for (std::size_t k = 0; k < kBands; ++k) {
                const double phase = kPiSbr / 64.0 * (static_cast<double>(k) + 0.5) * ((kWindow - 1) / 2.0);
                post_re[k] = std::cos(phase);
                post_im[k] = std::sin(phase);
            }
        }

        static double bessel(double x) {
            double term = 1.0;
            double sum = 1.0;
            for (int k = 1; k < 32; ++k) {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        }
    };

    static const Shared& shared() {
        static const Shared all;
        return all;
    }
};

namespace detail {

// The part of one subband over a frame that its own past (two columns) does not predict: 0 for a steady sinusoid, 1 for
// noise or more.
inline double residual(const std::vector<Analysis::Column>& x, std::size_t k) {
    double r00 = 0.0;
    double r11 = 0.0;
    double r22 = 0.0;
    std::complex<double> r01 = 0.0;
    std::complex<double> r02 = 0.0;
    std::complex<double> r12 = 0.0;
    for (std::size_t n = 2; n < x.size(); ++n) {
        const std::complex<double> a = x[n][k];
        const std::complex<double> b = x[n - 1][k];
        const std::complex<double> c = x[n - 2][k];
        r00 += std::norm(a);
        r11 += std::norm(b);
        r22 += std::norm(c);
        r01 += a * std::conj(b);
        r02 += a * std::conj(c);
        r12 += b * std::conj(c);
    }
    if (r00 <= 0.0 || r11 <= 0.0) {
        return 1.0;
    }
    // A little is added to the diagonal: the two past columns of a sinusoid say the same, and the equations have no single
    // answer without it.
    const double load = 1e-6 * (r11 + r22);
    r11 += load;
    r22 += load;
    const double det = r11 * r22 - std::norm(r12);
    if (det <= 0.0) {
        return std::clamp(1.0 - std::norm(r01) / (r00 * r11), 0.0, 1.0);
    }
    const std::complex<double> p1 = (r01 * r22 - r02 * std::conj(r12)) / det;
    const std::complex<double> p2 = (r02 * r11 - r01 * r12) / det;
    const double explained = std::real(p1 * std::conj(r01) + p2 * std::conj(r02));
    return std::clamp(1.0 - explained / r00, 0.0, 1.0);
}

template <std::size_t N>
inline void put_delta(aac::BitWriter& w, const std::array<tables::Code, N>& book, int delta) {
    const tables::Code& code = book[static_cast<std::size_t>(delta + static_cast<int>(N / 2))];
    w.put(code.bits, code.length);
}

// The first value in `first_bits`, then the differences from band to band, each within what its book can say.
template <std::size_t N>
inline void put_values(aac::BitWriter& w, const std::array<tables::Code, N>& book, unsigned first_bits, const std::vector<int>& values) {
    const int largest = static_cast<int>(N / 2);
    int previous = values.front();
    w.put(static_cast<unsigned>(previous), first_bits);
    for (std::size_t i = 1; i < values.size(); ++i) {
        const int delta = std::clamp(values[i] - previous, -largest, largest);
        put_delta(w, book, delta);
        previous += delta;
    }
}

inline void append(aac::BitWriter& to, const aac::BitWriter& from) {
    std::size_t left = from.bits();
    for (const std::uint8_t byte : from.bytes()) {
        const auto bits = static_cast<unsigned>(std::min<std::size_t>(left, 8));
        to.put(static_cast<unsigned>(byte) >> (8 - bits), bits);
        left -= bits;
    }
}

}  // namespace detail

// What the SBR data of one channel says about one frame.
struct ChannelData {
    unsigned envelopes = 1;                      // 1 (fine frequency resolution) or 4 (coarse), of equal length
    std::vector<std::vector<int>> envelope;      // energy of each band, in steps of 1.5 dB
    std::vector<std::vector<int>> noise;         // noise floor of each noise band
    std::vector<unsigned> inverse;               // how much the decoder whitens the low band of each noise band
    std::vector<bool> harmonics;                 // of each band of fine resolution: add a sinusoid; empty for none
    // The time grid of an attack: borders in slots, 0 first and kSlots last; empty for equal envelopes. `attack` is the
    // envelope that starts with it.
    std::vector<unsigned> grid;
    unsigned attack = 0;
};

namespace detail {

// The borders of a time grid with one at slot `attack` (1 to 13) and a short envelope from there, in steps that the syntax
// can write: from the start of the frame when the attack is on an even slot, from its end when it is on an odd one.
inline std::vector<unsigned> grid_of(unsigned attack) {
    std::vector<unsigned> steps;  // from the fixed end towards the attack and beyond
    const bool from_start = attack % 2 == 0;
    const unsigned first = from_start ? attack : kSlots - (attack + 2 <= kSlots ? attack + 2 : attack);
    for (unsigned left = first; left > 0;) {
        const unsigned step = std::min(left, 8U);
        steps.push_back(step);
        left -= step;
    }
    if (attack + 2 <= kSlots - (from_start ? 2U : 0U)) {
        steps.push_back(2);
    }
    std::vector<unsigned> borders = {from_start ? 0U : static_cast<unsigned>(kSlots)};
    for (const unsigned step : steps) {
        borders.push_back(from_start ? borders.back() + step : borders.back() - step);
    }
    borders.push_back(from_start ? static_cast<unsigned>(kSlots) : 0U);
    std::sort(borders.begin(), borders.end());
    return borders;
}

}  // namespace detail

// The analysis of one channel. It takes the input frame by frame, remembers enough of it to look back by the delay of the
// core, and describes the frame that the decoder is about to play.
class ChannelAnalyser {
public:
    // `tuned`: the estimates of the tuned model. Of `tools`, the sinusoids and the time grid are chosen here.
    ChannelData analyse(const float* pcm, const Bands& bands, const Analysis& bank, bool tuned = false,
                        const CodingTools& tools = CodingTools{}) {
        std::copy(history_.begin() + static_cast<std::ptrdiff_t>(kFrame), history_.end(), history_.begin());
        for (std::size_t n = 0; n < kFrame; ++n) {
            const float v = pcm[n];
            history_[history_.size() - kFrame + n] = std::isfinite(v) ? std::clamp(v, -1.0F, 1.0F) : 0.0F;
        }
        // The window of column c is centred 32 samples into the column, which starts kAnalysisLag before the frame.
        const std::size_t first = history_.size() - kFrame - kAnalysisLag - (kWindow / 2 - 32);
        std::vector<Analysis::Column> x;
        x.reserve(kColumns);
        for (std::size_t c = 0; c < kColumns; ++c) {
            x.push_back(bank.column(history_.data() + first + 64 * c));
        }
        ChannelData out = describe(x, bands, bank, tuned, tools, nullptr);
        columns_ = std::move(x);
        return out;
    }

    // The last analysed frame once more, on the time grid of `like`: the two channels of a coupled pair share one.
    ChannelData follow(const ChannelData& like, const Bands& bands, const Analysis& bank, bool tuned, const CodingTools& tools) {
        return describe(columns_, bands, bank, tuned, tools, &like);
    }

    // Of the last description: the energy of each envelope and band, per subband, and the noise of each noise band over
    // the rest, as linear values.
    const std::vector<std::vector<double>>& energies() const { return energies_; }
    const std::vector<double>& noise_parts() const { return noise_parts_; }

    // The slot of an attack in the high band, or 0: the energy of one slot far above that of the slots before it.
    static unsigned attack_of(const std::array<double, kSlots>& slots, double before, double quiet) {
        double earlier = before;
        double count = 1.0;
        for (unsigned t = 0; t < kSlots; ++t) {
            if (t >= 1 && t <= 13 && slots[t] > 6.0 * (earlier / count) + quiet && slots[t] > 4.0 * slots[t - 1] + quiet) {
                return t;
            }
            earlier += slots[t];
            count += 1.0;
        }
        return 0;
    }

private:
    ChannelData describe(const std::vector<Analysis::Column>& x, const Bands& bands, const Analysis& bank, bool tuned,
                         const CodingTools& tools, const ChannelData* like) {
        ChannelData out;
        // A transient: the high band of one quarter of the frame is far louder than that of the quarter before it.
        const std::array<std::size_t, 5> borders = {0, 8, 16, 24, kColumns};  // columns: slots 0, 4, 8, 12 and 15
        std::array<double, 4> quarter{};
        for (std::size_t q = 0; q < 4; ++q) {
            for (std::size_t c = borders[q]; c < borders[q + 1]; ++c) {
                for (std::size_t k = bands.high.front(); k < bands.high.back(); ++k) {
                    quarter[q] += std::norm(x[c][k]);
                }
            }
            quarter[q] /= static_cast<double>(borders[q + 1] - borders[q]);
        }
        const double quiet = 1e-9 * static_cast<double>(bands.high.back() - bands.high.front());
        for (std::size_t q = 1; q < 4; ++q) {
            if (quarter[q] > (tuned ? 3.0 : 6.0) * quarter[q - 1] + quiet) {
                out.envelopes = 4;
            }
        }

        if (like != nullptr) {
            out.envelopes = like->envelopes;
            out.grid = like->grid;
            out.attack = like->attack;
        } else if (tools.transients) {
            std::array<double, kSlots> slots{};
            for (std::size_t t = 0; t < kSlots; ++t) {
                for (std::size_t c = 2 * t; c < 2 * t + 2; ++c) {
                    for (std::size_t k = bands.high.front(); k < bands.high.back(); ++k) {
                        slots[t] += std::norm(x[c][k]);
                    }
                }
            }
            const unsigned attack = attack_of(slots, last_slot_, 2.0 * quiet);
            last_slot_ = slots[kSlots - 1];
            if (attack != 0) {
                out.grid = detail::grid_of(attack);
                out.envelopes = static_cast<unsigned>(out.grid.size() - 1);
                out.attack = static_cast<unsigned>(std::find(out.grid.begin(), out.grid.end(), attack) - out.grid.begin());
            }
        }

        // How noisy the low band is that the decoder copies to the high one.
        const double white = bank.noise_residual();
        double source = 0.0;
        double weight = 0.0;
        for (std::size_t k = 1; k < bands.high.front(); ++k) {
            double energy = 0.0;
            for (const auto& column : x) {
                energy += std::norm(column[k]);
            }
            source += energy * std::min(1.0, detail::residual(x, k) / white);
            weight += energy;
        }
        source = weight > 0.0 ? source / weight : 1.0;

        // Sinusoids: a band of the high band with one subband, near its middle, that is a steady tone and holds most of the
        // energy, while what is copied there is mostly noise. Only for a frame of one envelope.
        std::vector<double> tone(bands.high.size() - 1, 0.0);  // the energy of that subband
        if (tools.harmonics && out.envelopes == 1 && source > 0.3) {
            for (std::size_t b = 0; b + 1 < bands.high.size(); ++b) {
                const unsigned lo = bands.high[b];
                const unsigned hi = bands.high[b + 1];
                double total = 0.0;
                double peak = 0.0;
                unsigned at = lo;
                for (unsigned k = lo; k < hi; ++k) {
                    double energy = 0.0;
                    for (const auto& column : x) {
                        energy += std::norm(column[k]);
                    }
                    total += energy;
                    if (energy > peak) {
                        peak = energy;
                        at = k;
                    }
                }
                const unsigned middle = (lo + hi) / 2;
                if (peak > quiet * kColumns && peak > 0.7 * total && at + 1 >= middle && at <= middle + 1 &&
                    detail::residual(x, at) / white < 0.1) {
                    if (out.harmonics.empty()) {
                        out.harmonics.assign(bands.high.size() - 1, false);
                    }
                    out.harmonics[b] = true;
                    tone[b] = peak / kColumns;
                }
            }
        }

        const std::vector<unsigned>& limits = out.envelopes == 1 ? bands.high : bands.low;
        energies_.clear();
        for (std::size_t e = 0; e < out.envelopes; ++e) {
            const std::size_t from = !out.grid.empty() ? 2 * out.grid[e] : out.envelopes == 1 ? 0 : borders[e];
            const std::size_t to = !out.grid.empty() ? 2 * out.grid[e + 1] : out.envelopes == 1 ? kColumns : borders[e + 1];
            std::vector<int> values;
            std::vector<double> linear;
            for (std::size_t b = 0; b + 1 < limits.size(); ++b) {
                double energy = 0.0;
                for (std::size_t c = from; c < to; ++c) {
                    for (unsigned k = limits[b]; k < limits[b + 1]; ++k) {
                        energy += std::norm(x[c][k]);
                    }
                }
                energy /= static_cast<double>((to - from) * (limits[b + 1] - limits[b]));
                // With a sinusoid the decoder gives the one subband the energy of the band: that of the tone itself.
                if (!out.harmonics.empty() && tone[b] > 0.0) {
                    energy = tone[b];
                }
                linear.push_back(energy);
                const double value = 2.0 * std::log2(energy * bank.decoder_scale() / 64.0 + 1e-30);
                // The tuned model rounds up: what a decoder gives back comes short of what is asked, by about that.
                values.push_back(std::clamp(static_cast<int>(std::floor(value + (tuned ? 1.25 : 0.5))), 0, 127));
            }
            out.envelope.push_back(std::move(values));
            energies_.push_back(std::move(linear));
        }

        // How noisy the high band is, beside the low one.
        std::vector<int> floors;
        noise_parts_.clear();
        for (std::size_t n = 0; n + 1 < bands.noise.size(); ++n) {
            double sum = 0.0;
            double total = 0.0;
            for (std::size_t k = bands.noise[n]; k < bands.noise[n + 1]; ++k) {
                double energy = 0.0;
                for (const auto& column : x) {
                    energy += std::norm(column[k]);
                }
                sum += energy * std::min(1.0, detail::residual(x, k) / white);
                total += energy;
            }
            const double target = total > 0.0 ? sum / total : 1.0;
            // The part of the energy that has to be added as noise, on top of what the copy already brings.
            const double part = std::clamp((target - source) / std::max(1.0 - source, 0.05), 0.02, 0.97);
            const double q = part / (1.0 - part);
            noise_parts_.push_back(q);
            floors.push_back(std::clamp(static_cast<int>(std::floor((tuned ? 7.0 : 6.0) - std::log2(q) + 0.5)), 0, 30));
            const double excess = target - source;
            out.inverse.push_back(excess > 0.6 ? 3U : excess > 0.4 ? 2U : excess > 0.2 ? 1U : 0U);
        }
        out.noise.assign(out.envelopes > 1 ? 2 : 1, floors);
        return out;
    }

    std::array<float, kHistory + kFrame> history_{};
    std::vector<std::vector<double>> energies_;
    std::vector<double> noise_parts_;
    double last_slot_ = 0.0;
    std::vector<Analysis::Column> columns_;
};

namespace detail {

inline void write_grid(aac::BitWriter& w, const ChannelData& d) {
    if (!d.grid.empty()) {
        // The borders between the fixed ends, all of low resolution. An even attack is written from the start of the frame
        // (VARFIX), an odd one from its end (FIXVAR); bs_pointer says which envelope starts with it.
        const unsigned envelopes = static_cast<unsigned>(d.grid.size() - 1);
        const bool from_start = d.grid[d.attack] % 2 == 0;
        w.put(from_start ? 2U : 1U, 2);      // bs_frame_class
        w.put(0, 2);                         // the variable border stays at the frame boundary
        w.put(envelopes - 1, 2);             // bs_num_rel
        for (unsigned i = 0; i + 1 < envelopes; ++i) {
            const unsigned step = from_start ? d.grid[i + 1] - d.grid[i] : d.grid[envelopes - i] - d.grid[envelopes - i - 1];
            w.put((step - 2) / 2, 2);
        }
        unsigned bits = 0;
        while ((1U << bits) < envelopes + 1) {
            ++bits;
        }
        w.put(from_start ? d.attack + 1 : envelopes + 1 - d.attack, bits);  // bs_pointer
        w.put(0, envelopes);                 // bs_freq_res of each
        return;
    }
    w.put(0, 2);                             // bs_frame_class: FIXFIX
    w.put(d.envelopes == 1 ? 0U : 2U, 2);    // number of envelopes, as a power of two
    w.put(d.envelopes == 1 ? 1U : 0U, 1);    // bs_freq_res
}

inline void write_directions(aac::BitWriter& w, const ChannelData& d) {
    for (std::size_t i = 0; i < d.envelope.size() + d.noise.size(); ++i) {
        w.put(0, 1);  // every envelope and noise floor along frequency: a lost frame spoils nothing after it
    }
}

inline void write_inverse(aac::BitWriter& w, const ChannelData& d) {
    for (const unsigned mode : d.inverse) {
        w.put(mode, 2);
    }
}

// `balance`: the values are those of the second channel of a coupled pair, with books of their own.
inline void write_envelopes(aac::BitWriter& w, const ChannelData& d, bool balance = false) {
    for (const auto& values : d.envelope) {
        if (balance) {
            put_values(w, tables::kBalanceFine, 6, values);
        } else {
            put_values(w, tables::kEnvelopeFine, 7, values);
        }
    }
}

inline void write_noise(aac::BitWriter& w, const ChannelData& d, bool balance = false) {
    for (const auto& values : d.noise) {
        if (balance) {
            put_values(w, tables::kBalanceCoarse, 5, values);
        } else {
            put_values(w, tables::kEnvelopeCoarse, 5, values);
        }
    }
}

}  // namespace detail

// The whole fill element of one access unit: header and data for one channel element of one or two channels. With
// `with_header` false the decoder keeps the header it has; the first access unit of a super frame always carries it, so a
// receiver can start at any super frame.
// `ps`, when not null, is parametric stereo data (ps_encoder.hpp), carried as the extended data of a single channel.
// `coupled`: the two channels are a level and a balance (couple()) with one grid and one inverse filtering.
inline aac::BitWriter fill_element(const Header& header, const std::vector<ChannelData>& channels, const aac::BitWriter* ps = nullptr,
                                   bool coupled = false, bool with_header = true) {
    coupled = coupled && channels.size() == 2;
    aac::BitWriter data;
    data.put(with_header ? 1U : 0U, 1);  // bs_header_flag
    if (with_header) {
        data.put(0, 1);  // bs_amp_res: 1.5 dB
        data.put(header.start_freq, 4);
        data.put(header.stop_freq, 4);
        data.put(0, 3);  // bs_xover_band
        data.put(0, 2);  // reserved
        data.put(0, 1);  // bs_header_extra_1: the default scale
        data.put(0, 1);  // bs_header_extra_2: the default limiter and smoothing
    }
    data.put(0, 1);  // bs_data_extra
    if (channels.size() == 2) {
        data.put(coupled ? 1U : 0U, 1);  // bs_coupling
    }
    if (coupled) {
        detail::write_grid(data, channels[0]);
        detail::write_directions(data, channels[0]);
        detail::write_directions(data, channels[1]);
        detail::write_inverse(data, channels[0]);
        for (std::size_t c = 0; c < 2; ++c) {
            detail::write_envelopes(data, channels[c], c == 1);
            detail::write_noise(data, channels[c], c == 1);
        }
    } else {
        for (const ChannelData& d : channels) {
            detail::write_grid(data, d);
        }
        for (const ChannelData& d : channels) {
            detail::write_directions(data, d);
        }
        for (const ChannelData& d : channels) {
            detail::write_inverse(data, d);
        }
        for (const ChannelData& d : channels) {
            detail::write_envelopes(data, d);
        }
        for (const ChannelData& d : channels) {
            detail::write_noise(data, d);
        }
    }
    for (const ChannelData& d : channels) {
        data.put(d.harmonics.empty() ? 0U : 1U, 1);  // bs_add_harmonic_flag
        for (const bool harmonic : d.harmonics) {
            data.put(harmonic ? 1U : 0U, 1);
        }
    }
    if (ps == nullptr) {
        data.put(0, 1);  // bs_extended_data
    } else {
        data.put(1, 1);
        const std::size_t bytes = (2 + ps->bits() + 7) / 8;
        if (bytes < 15) {
            data.put(static_cast<unsigned>(bytes), 4);
        } else {
            data.put(15, 4);
            data.put(static_cast<unsigned>(bytes - 15), 8);
        }
        data.put(2, 2);  // bs_extension_id: parametric stereo
        detail::append(data, *ps);
        for (std::size_t left = bytes * 8 - 2 - ps->bits(); left > 0; --left) {
            data.put(0, 1);
        }
    }

    const std::size_t count = (4 + data.bits() + 7) / 8;  // bytes of the extension payload
    aac::BitWriter w;
    w.put(kIdFill, 3);
    if (count < 15) {
        w.put(static_cast<unsigned>(count), 4);
    } else {
        w.put(15, 4);
        w.put(static_cast<unsigned>(std::min<std::size_t>(count - 14, 255)), 8);
    }
    w.put(kExtSbrData, 4);
    detail::append(w, data);
    for (std::size_t left = count * 8 - 4 - data.bits(); left > 0; --left) {
        w.put(0, 1);
    }
    return w;
}

// The two channels of a pair as the level of both and the balance between them, from the linear energies and noise of each
// (ChannelAnalyser). Both must have the same time grid. Steps of 1.5 dB for the envelopes and 3 dB for the noise, as the
// channels apart; a step of the balance is a factor of two (envelopes) or four (noise) between left and right.
inline std::vector<ChannelData> couple(const std::vector<ChannelData>& apart, const std::array<const ChannelAnalyser*, 2>& sides,
                                       const Analysis& bank, bool tuned) {
    std::vector<ChannelData> out = apart;
    for (std::size_t e = 0; e < out[0].envelope.size(); ++e) {
        for (std::size_t b = 0; b < out[0].envelope[e].size(); ++b) {
            const double left = sides[0]->energies()[e][b] + 1e-30;
            const double right = sides[1]->energies()[e][b] + 1e-30;
            const double level = 2.0 * std::log2(0.5 * (left + right) * bank.decoder_scale() / 64.0);
            out[0].envelope[e][b] = std::clamp(static_cast<int>(std::floor(level + (tuned ? 1.25 : 0.5))), 0, 127);
            out[1].envelope[e][b] = std::clamp(static_cast<int>(std::floor(12.0 + std::log2(left / right) + 0.5)), 0, 24);
        }
    }
    const double offset = tuned ? 7.0 : 6.0;  // as for a channel apart
    for (std::size_t n = 0; n < sides[0]->noise_parts().size(); ++n) {
        const double left = sides[0]->noise_parts()[n];
        const double right = sides[1]->noise_parts()[n];
        const int level = std::clamp(static_cast<int>(std::floor(offset - std::log2(0.5 * (left + right)) + 0.5)), 0, 30);
        const int balance = std::clamp(static_cast<int>(std::floor(6.0 + 0.5 * std::log2(left / right) + 0.5)), 0, 12);
        for (std::size_t e = 0; e < out[0].noise.size(); ++e) {
            out[0].noise[e][n] = level;
            out[1].noise[e][n] = balance;
        }
    }
    for (std::size_t n = 0; n < out[0].inverse.size(); ++n) {
        out[0].inverse[n] = std::max(apart[0].inverse[n], apart[1].inverse[n]);
    }
    return out;
}

// Everything of SBR for a stream: the down-mix to the core rate and the data of the high band, frame by frame.
class Encoder {
public:
    Encoder(unsigned channels, unsigned bitrate_kbps, unsigned rate = 48000, bool improved = true, bool tuned = false,
            const CodingTools& tools = CodingTools{})
        : tools_(tools), channels_(channels), header_(header_for(channels, bitrate_kbps, rate, improved)), bands_(bands(header_, rate)), analysers_(channels),
          down_(channels), tuned_(tuned) {}

    const Header& header() const { return header_; }

    // `pcm` holds kFrame samples per channel, interleaved. `core` receives kCoreFrame per channel, interleaved; the return
    // value is the fill element that describes the frame the decoder plays with them.
    aac::BitWriter process(const float* pcm, float* core, const aac::BitWriter* ps = nullptr, bool with_header = true) {
        std::vector<ChannelData> data;
        std::array<float, kFrame> one{};
        std::array<float, kCoreFrame> half{};
        for (unsigned c = 0; c < channels_; ++c) {
            for (std::size_t n = 0; n < kFrame; ++n) {
                one[n] = pcm[n * channels_ + c];
            }
            data.push_back(analysers_[c].analyse(one.data(), bands_, bank_, tuned_, tools_));
            for (float& v : one) {
                v = std::isfinite(v) ? std::clamp(v, -1.0F, 1.0F) : 0.0F;
            }
            down_[c].process(one.data(), half.data());
            for (std::size_t n = 0; n < kCoreFrame; ++n) {
                core[n * channels_ + c] = half[n];
            }
        }
        if (tools_.coupling && channels_ == 2) {
            // One grid for both: the one with more envelopes, the other channel described again on it.
            if (data[0].envelopes != data[1].envelopes || data[0].grid != data[1].grid) {
                const std::size_t lead = data[1].envelopes > data[0].envelopes ? 1 : 0;
                data[1 - lead] = analysers_[1 - lead].follow(data[lead], bands_, bank_, tuned_, tools_);
            }
            return fill_element(header_, couple(data, {&analysers_[0], &analysers_[1]}, bank_, tuned_), ps, true, with_header);
        }
        return fill_element(header_, data, ps, false, with_header);
    }

private:
    CodingTools tools_;
    unsigned channels_;
    Header header_;
    Bands bands_;
    Analysis bank_;
    std::vector<ChannelAnalyser> analysers_;
    std::vector<Downsampler> down_;
    bool tuned_;
};

}  // namespace synwave::encoder::sbr
