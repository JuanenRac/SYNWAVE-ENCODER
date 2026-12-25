// =============================================================================
// SYNWAVE - include/synwave/aac_encoder.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "synwave/aac_stages.hpp"
#include "synwave/aac_tables.hpp"
#include "synwave/aac_tns.hpp"
#include "synwave/codec.hpp"
#include "synwave/coding_tools.hpp"
#include "synwave/dabplus_superframe.hpp"
#include "synwave/kernels.hpp"
#include "synwave/ps_encoder.hpp"
#include "synwave/sbr_encoder.hpp"

namespace synwave::encoder::aac {

// SYNWAVE's own AAC LC encoder for DAB+: 960 samples per access unit at 48 or 32 kHz, mono or stereo. Long, start, short and
// stop windows, mid/side stereo per band, a simple masking model and a loop that shares the bytes of a whole audio super
// frame between its access units. Written from ISO/IEC 14496-3 and ETSI TS 102 563. Without spectral band replication it
// is meant for the higher bit rates (about 96 kbit/s and up for stereo). With it (sbr_encoder.hpp, off unless asked for
// above 48 kbit/s, always used at 48 and below) the core here runs at 24 kHz; with parametric stereo too (ps_encoder.hpp,
// off unless asked for) it codes one channel. AAC may be covered by patents: see docs/CODEC_STAGES.md.

// Scale factor band limits of the 960 and 120 line transforms at 48 and 32 kHz.
inline constexpr std::array<std::uint16_t, 50> kLongBands = {
    0,   4,   8,   12,  16,  20,  24,  28,  32,  36,  40,  48,  56,  64,  72,  80,  88,  96,  108, 120, 132, 144, 160, 176, 196,
    216, 240, 264, 292, 320, 352, 384, 416, 448, 480, 512, 544, 576, 608, 640, 672, 704, 736, 768, 800, 832, 864, 896, 928, 960};
inline constexpr std::array<std::uint16_t, 15> kShortBands = {0, 4, 8, 12, 16, 20, 28, 36, 44, 56, 68, 80, 96, 112, 120};
// The same at 24 kHz, the core under spectral band replication.
inline constexpr std::array<std::uint16_t, 47> kLongBands24 = {
    0,   4,   8,   12,  16,  20,  24,  28,  32,  36,  40,  44,  52,  60,  68,  76,  84,  92,  100, 108, 116, 124, 136, 148,
    160, 172, 188, 204, 220, 240, 260, 284, 308, 336, 364, 396, 432, 468, 508, 552, 600, 652, 704, 768, 832, 896, 960};
inline constexpr std::array<std::uint16_t, 16> kShortBands24 = {0, 4, 8, 12, 16, 20, 24, 28, 36, 44, 52, 64, 76, 92, 108, 120};
// And at 16 kHz, the core under spectral band replication of a 32 kHz programme.
inline constexpr std::array<std::uint16_t, 43> kLongBands16 = {
    0,   8,   16,  24,  32,  40,  48,  56,  64,  72,  80,  88,  100, 112, 124, 136, 148, 160, 172, 184, 196, 212,
    228, 244, 260, 280, 300, 320, 344, 368, 396, 424, 456, 492, 532, 572, 616, 664, 716, 772, 832, 896, 960};
inline constexpr std::array<std::uint16_t, 16> kShortBands16 = {0, 4, 8, 12, 16, 20, 24, 28, 32, 40, 48, 60, 72, 88, 108, 120};

namespace detail {

constexpr int kZeroBook = 0;
constexpr int kEscapeBook = 11;
constexpr std::size_t kBandsPerWindow = 49;

// Largest magnitude of each code book; book 11 goes on with an escape.
inline int largest_of(int book) {
    static constexpr std::array<int, 12> lav = {0, 1, 1, 2, 2, 4, 4, 7, 7, 12, 12, kMaxQuantised};
    return lav[static_cast<std::size_t>(book)];
}

inline void put_code(BitWriter& w, const tables::Code& code) { w.put(code.bits, code.length); }

// A writer that only counts, for the choice of the code books.
struct BitCounter {
    std::size_t used = 0;
    void put(unsigned, unsigned bits) { used += bits; }
};

inline void put_code(BitCounter& w, const tables::Code& code) { w.used += code.length; }

// The codewords of one band with one code book.
template <class Writer>
inline void write_band(Writer& w, int book, const int* q, std::size_t count) {
    if (book <= 4) {  // four values to a codeword
        for (std::size_t i = 0; i + 3 < count; i += 4) {
            const bool is_signed = book <= 2;
            unsigned index = 0;
            for (std::size_t j = 0; j < 4; ++j) {
                index = index * 3 + static_cast<unsigned>(is_signed ? q[i + j] + 1 : std::abs(q[i + j]));
            }
            const auto& table = book == 1 ? tables::kBook1 : book == 2 ? tables::kBook2 : book == 3 ? tables::kBook3 : tables::kBook4;
            put_code(w, table[index]);
            for (std::size_t j = 0; !is_signed && j < 4; ++j) {
                if (q[i + j] != 0) {
                    w.put(q[i + j] < 0 ? 1U : 0U, 1);
                }
            }
        }
        return;
    }
    for (std::size_t i = 0; i + 1 < count; i += 2) {
        const int a = std::abs(q[i]);
        const int b = std::abs(q[i + 1]);
        if (book <= 6) {
            const auto& table = book == 5 ? tables::kBook5 : tables::kBook6;
            put_code(w, table[static_cast<std::size_t>((q[i] + 4) * 9 + q[i + 1] + 4)]);
            continue;
        }
        if (book <= 8) {
            put_code(w, (book == 7 ? tables::kBook7 : tables::kBook8)[static_cast<std::size_t>(a * 8 + b)]);
        } else if (book <= 10) {
            put_code(w, (book == 9 ? tables::kBook9 : tables::kBook10)[static_cast<std::size_t>(a * 13 + b)]);
        } else {
            put_code(w, tables::kBook11[static_cast<std::size_t>(std::min(a, 16) * 17 + std::min(b, 16))]);
        }
        for (const int v : {q[i], q[i + 1]}) {
            if (v != 0) {
                w.put(v < 0 ? 1U : 0U, 1);
            }
        }
        if (book == kEscapeBook) {
            for (const int v : {a, b}) {
                if (v >= 16) {
                    unsigned bits = 4;
                    while ((v >> (bits + 1)) != 0) {
                        ++bits;
                    }
                    for (unsigned n = 4; n < bits; ++n) {
                        w.put(1, 1);
                    }
                    w.put(0, 1);
                    w.put(static_cast<unsigned>(v) - (1U << bits), bits);
                }
            }
        }
    }
}

// The bands of one channel of one frame, in the order of the bit stream: group after group, and inside a group band after
// band, each band holding the lines of all the windows of the group one window after the other.
struct Layout {
    bool short_windows = false;
    unsigned groups = 1;
    unsigned max_sfb = 0;
    std::vector<std::size_t> start;  // first line of each band in the reordered spectrum, and the end
};

// What one scale factor makes of one band. It does not depend on the allowed noise, so the passes that look for the level of
// the noise share it.
struct Probe {
    int sf = 0;
    int largest = 0;
    bool counted = false;
    double noise = 0.0;    // squared error of the decoded band
    double decoded = 0.0;  // its energy
    std::array<std::uint32_t, 12> bits{};  // with each code book that can say these values
};

struct Channel {
    std::vector<double> x;      // spectrum in bit stream order
    std::vector<double> power;  // |x| to the power 3/4
    std::vector<double> mask;   // allowed noise of each band before the common offset
    bool match_energy = true;   // nudge each scale factor so that the decoded band has the energy of the source
    // Of each band, from x and power (prepare()).
    std::vector<double> energy;
    std::vector<double> peak;  // the largest of power
    std::vector<int> lowest;   // the smallest scale factor that keeps every value within 8191; -1 for a band of nothing
    mutable std::vector<std::int16_t> slot;  // where the probe of a band and scale factor is, plus one
    mutable std::vector<Probe> probes;
    tns::Filter tns;  // temporal noise shaping: the filter that has been taken out of x
};

inline void prepare(Channel& c, const Layout& layout) {
    const std::size_t bands = layout.start.size() - 1;
    c.energy.assign(bands, 0.0);
    c.peak.assign(bands, 0.0);
    c.lowest.assign(bands, -1);
    c.slot.assign(bands * 256, 0);
    c.probes.clear();
    c.probes.reserve(bands * 24);
    for (std::size_t b = 0; b < bands; ++b) {
        double energy = 0.0;
        double peak = 0.0;
        for (std::size_t i = layout.start[b]; i < layout.start[b + 1]; ++i) {
            energy += c.x[i] * c.x[i];
            peak = std::max(peak, c.power[i]);
        }
        c.energy[b] = energy;
        c.peak[b] = peak;
        if (peak > 0.0) {
            const int low = kScaleFactorOffset + static_cast<int>(std::ceil(std::log2(peak / 8190.0) * 16.0 / 3.0));
            c.lowest[b] = std::clamp(low, 0, 255);
        }
    }
}

// The powers that the quantiser needs, worked out once.
struct Powers {
    std::array<double, 256> step{};  // of a scale factor
    std::array<double, 256> down{};  // step to the power -3/4
    std::array<double, kMaxQuantised + 1> back{};  // m to the power 4/3
    Powers() {
        for (int sf = 0; sf < 256; ++sf) {
            step[static_cast<std::size_t>(sf)] = std::pow(2.0, 0.25 * (sf - kScaleFactorOffset));
            down[static_cast<std::size_t>(sf)] = std::pow(step[static_cast<std::size_t>(sf)], -0.75);
        }
        for (int m = 0; m <= kMaxQuantised; ++m) {
            back[static_cast<std::size_t>(m)] = static_cast<double>(m) * std::cbrt(static_cast<double>(m));
        }
    }
};

inline const Powers& powers() {
    static const Powers all;
    return all;
}

// A new probe of band b with scale factor sf.
SYNWAVE_VECTOR inline Probe measure(const Channel& c, std::size_t b, std::size_t from, std::size_t size, int sf) {
    const Powers& t = powers();
    Probe p;
    p.sf = sf;
    if (c.peak[b] * t.down[static_cast<std::size_t>(sf)] + 0.4054 < 1.0) {
        p.noise = c.energy[b];  // every value is zero: the error is the band itself
        return p;
    }
    std::array<int, kFrameSamples> m;
    kernels::magnitudes(c.power.data() + from, t.down[static_cast<std::size_t>(sf)], static_cast<double>(kMaxQuantised), m.data(), size);
    const kernels::Errors e =
        kernels::errors(c.x.data() + from, m.data(), t.back.data(), t.step[static_cast<std::size_t>(sf)], size);
    p.noise = e.noise;
    p.decoded = e.decoded;
    p.largest = e.largest;
    return p;
}

// The probe of band b with scale factor sf, made now or before.
inline int probe(const Channel& c, const Layout& layout, std::size_t b, int sf) {
    std::int16_t& slot = c.slot[b * 256 + static_cast<std::size_t>(sf)];
    if (slot != 0) {
        return slot - 1;
    }
    c.probes.push_back(measure(c, b, layout.start[b], layout.start[b + 1] - layout.start[b], sf));
    slot = static_cast<std::int16_t>(c.probes.size());
    return slot - 1;
}

// The quantised values of band b at scale factor sf.
inline void values_of(const Channel& c, const Layout& layout, std::size_t b, int sf, int* q) {
    const Powers& t = powers();
    const std::size_t from = layout.start[b];
    const std::size_t size = layout.start[b + 1] - from;
    kernels::magnitudes(c.power.data() + from, t.down[static_cast<std::size_t>(sf)], static_cast<double>(kMaxQuantised), q, size);
    for (std::size_t i = 0; i < size; ++i) {
        q[i] = c.x[from + i] < 0 ? -q[i] : q[i];
    }
}

// The bits of every codeword of every code book, with its sign bits, by the index that write_band uses.
struct Lengths {
    std::array<std::array<std::uint8_t, 289>, 12> of{};
    template <std::size_t N>
    void take(int book, const std::array<tables::Code, N>& table, int base, int digits, bool sign_bits) {
        for (std::size_t i = 0; i < N; ++i) {
            unsigned bits = table[i].length;
            std::size_t left = i;
            for (int d = 0; sign_bits && d < digits; ++d, left /= static_cast<std::size_t>(base)) {
                bits += left % static_cast<std::size_t>(base) != 0 ? 1U : 0U;
            }
            of[static_cast<std::size_t>(book)][i] = static_cast<std::uint8_t>(bits);
        }
    }
    Lengths() {
        take(1, tables::kBook1, 3, 4, false);
        take(2, tables::kBook2, 3, 4, false);
        take(3, tables::kBook3, 3, 4, true);
        take(4, tables::kBook4, 3, 4, true);
        take(5, tables::kBook5, 9, 2, false);
        take(6, tables::kBook6, 9, 2, false);
        take(7, tables::kBook7, 8, 2, true);
        take(8, tables::kBook8, 8, 2, true);
        take(9, tables::kBook9, 13, 2, true);
        take(10, tables::kBook10, 13, 2, true);
        take(11, tables::kBook11, 17, 2, true);
    }
};

inline const Lengths& lengths() {
    static const Lengths all;
    return all;
}

// The bits of the values q (none above `largest`) with every code book that can say them.
inline void count_books(const int* q, std::size_t size, int largest, std::array<std::uint32_t, 12>& bits) {
    const auto& t = lengths().of;
    bits.fill(0);
    if (largest <= 2) {
        for (std::size_t i = 0; i + 3 < size; i += 4) {
            const int a = q[i];
            const int b = q[i + 1];
            const int c = q[i + 2];
            const int d = q[i + 3];
            const auto u = static_cast<std::size_t>(std::abs(a) * 27 + std::abs(b) * 9 + std::abs(c) * 3 + std::abs(d));
            bits[3] += t[3][u];
            bits[4] += t[4][u];
            if (largest <= 1) {
                const auto v = static_cast<std::size_t>(a * 27 + b * 9 + c * 3 + d + 40);
                bits[1] += t[1][v];
                bits[2] += t[2][v];
            }
        }
    }
    for (std::size_t i = 0; i + 1 < size; i += 2) {
        const int a = std::abs(q[i]);
        const int b = std::abs(q[i + 1]);
        if (largest <= 4) {
            const auto u = static_cast<std::size_t>((q[i] + 4) * 9 + q[i + 1] + 4);
            bits[5] += t[5][u];
            bits[6] += t[6][u];
        }
        if (largest <= 7) {
            const auto u = static_cast<std::size_t>(a * 8 + b);
            bits[7] += t[7][u];
            bits[8] += t[8][u];
        }
        if (largest <= 12) {
            const auto u = static_cast<std::size_t>(a * 13 + b);
            bits[9] += t[9][u];
            bits[10] += t[10][u];
        }
        bits[11] += t[11][static_cast<std::size_t>(std::min(a, 16) * 17 + std::min(b, 16))];
        for (const int v : {a, b}) {
            if (v >= 16) {  // the escape: n - 4 ones, a zero and n bits
                unsigned n = 4;
                while ((v >> (n + 1)) != 0) {
                    ++n;
                }
                bits[11] += 2 * n - 3;
            }
        }
    }
}

// The choices for one channel: of each band the scale factor written (-1: none), the one its values are quantised with (-1:
// all zero), the code book and the bits of its codewords.
struct Quantised {
    std::vector<int> sf;
    std::vector<int> quantised_with;
    std::vector<int> book;
    std::size_t spectral_bits = 0;
};

// Scale factors for an allowed noise of mask times `factor`, then the cheapest code books.
inline Quantised quantise_channel(const Channel& c, const Layout& layout, double factor) {
    const std::size_t bands = layout.start.size() - 1;
    Quantised out{std::vector<int>(bands, -1), std::vector<int>(bands, -1), std::vector<int>(bands, kZeroBook)};
    std::vector<int> chosen(bands, -1);  // the probe of each band
    int previous = -1;
    for (std::size_t b = 0; b < bands; ++b) {
        const double allowed = c.mask[b] * factor;
        const double energy = c.energy[b];
        if (energy <= allowed || c.lowest[b] < 0) {
            continue;
        }
        int low = c.lowest[b];
        int high = 255;
        while (low < high) {
            const int middle = (low + high + 1) / 2;
            if (c.probes[static_cast<std::size_t>(probe(c, layout, b, middle))].noise <= allowed) {
                low = middle;
            } else {
                high = middle - 1;
            }
        }
        int sf = low;
        if (previous >= 0) {
            sf = std::clamp(sf, previous - 60, previous + 60);
        }
        const int at = probe(c, layout, b, sf);
        const Probe& p = c.probes[static_cast<std::size_t>(at)];
        chosen[b] = at;
        out.quantised_with[b] = sf;
        if (c.match_energy) {
            // Coarse steps leave a band louder or quieter than it was: the same values with a scale factor up to three
            // steps (of 1.5 dB each) away give it back its energy.
            if (p.decoded > 0.0) {
                sf += static_cast<int>(std::clamp(std::round(2.0 * std::log2(energy / p.decoded)), -3.0, 3.0));
                sf = std::clamp(sf, 0, 255);
                if (previous >= 0) {
                    sf = std::clamp(sf, previous - 60, previous + 60);
                }
            }
        }
        if (p.largest > 0) {
            out.sf[b] = sf;
            previous = sf;
        }
    }
    // Code books: for each group the sequence with the fewest bits, counting the 4 + 5 (short: 4 + 3) bits of a new section.
    const std::size_t per_group = layout.max_sfb;
    const std::size_t section_bits = layout.short_windows ? 7 : 9;
    constexpr std::size_t kNever = static_cast<std::size_t>(1) << 40;
    std::vector<std::array<int, 12>> from_book(per_group);
    std::vector<std::array<std::uint32_t, 12>> band_bits(per_group);
    std::vector<int> largest_in(per_group);
    for (std::size_t g = 0; g < layout.groups && per_group > 0; ++g) {
        std::array<std::size_t, 12> cost{};
        for (std::size_t sfb = 0; sfb < per_group; ++sfb) {
            const std::size_t b = g * per_group + sfb;
            const std::size_t size = layout.start[b + 1] - layout.start[b];
            int largest = 0;
            if (chosen[b] >= 0) {
                Probe& p = c.probes[static_cast<std::size_t>(chosen[b])];
                largest = p.largest;
                if (!p.counted) {
                    std::array<int, kFrameSamples> q;
                    values_of(c, layout, b, p.sf, q.data());
                    count_books(q.data(), size, largest, p.bits);
                    p.counted = true;
                }
                band_bits[sfb] = p.bits;
            } else {  // nothing but zeros
                const auto& t = lengths().of;
                const auto quads = static_cast<std::uint32_t>(size / 4);
                const auto pairs = static_cast<std::uint32_t>(size / 2);
                band_bits[sfb] = {0,
                                  quads * t[1][40], quads * t[2][40], quads * t[3][0], quads * t[4][0],
                                  pairs * t[5][40], pairs * t[6][40], pairs * t[7][0], pairs * t[8][0],
                                  pairs * t[9][0], pairs * t[10][0], pairs * t[11][0]};
            }
            largest_in[sfb] = largest;
            const auto best = static_cast<int>(std::min_element(cost.begin(), cost.end()) - cost.begin());
            std::array<std::size_t, 12> next{};
            for (int book = 0; book < 12; ++book) {
                const auto k = static_cast<std::size_t>(book);
                std::size_t bits = kNever;
                if (largest == 0 && book == kZeroBook) {
                    bits = 0;
                } else if (book != kZeroBook && largest <= largest_of(book)) {
                    bits = band_bits[sfb][k] + (largest == 0 ? 1U : 0U);
                }
                const std::size_t keep = sfb == 0 ? kNever : cost[k];
                const std::size_t change = (sfb == 0 ? 0 : cost[static_cast<std::size_t>(best)]) + section_bits;
                next[k] = std::min(keep, change) + bits;
                from_book[sfb][k] = keep <= change ? book : best;
            }
            cost = next;
        }
        int book = static_cast<int>(std::min_element(cost.begin(), cost.end()) - cost.begin());
        for (std::size_t sfb = per_group; sfb-- > 0;) {
            out.book[g * per_group + sfb] = book;
            if (book != kZeroBook) {
                out.spectral_bits += band_bits[sfb][static_cast<std::size_t>(book)];
            }
            book = from_book[sfb][static_cast<std::size_t>(book)];
        }
    }
    return out;
}

// The codewords of all bands of a channel, or only their number.
inline void write_spectrum(BitWriter& w, const Channel& c, const Layout& layout, const Quantised& d) {
    std::array<int, kFrameSamples> q;
    for (std::size_t b = 0; b < d.book.size(); ++b) {
        if (d.book[b] == kZeroBook) {
            continue;
        }
        const std::size_t size = layout.start[b + 1] - layout.start[b];
        if (d.quantised_with[b] >= 0) {
            values_of(c, layout, b, d.quantised_with[b], q.data());
        } else {
            std::fill_n(q.begin(), size, 0);
        }
        write_band(w, d.book[b], q.data(), size);
    }
}

inline void write_spectrum(BitCounter& w, const Channel&, const Layout&, const Quantised& d) { w.used += d.spectral_bits; }

// individual_channel_stream without ics_info, preceded by the global gain; `info` is written after the gain when not null.
template <class Writer>
inline void write_channel(Writer& w, const Channel& c, const Layout& layout, const Quantised& d, const BitWriter* info) {
    const std::size_t per_group = layout.max_sfb;
    int gain = 0;
    for (std::size_t b = 0; b < d.book.size(); ++b) {
        if (d.sf[b] >= 0) {
            gain = d.sf[b];
            break;
        }
    }
    w.put(static_cast<unsigned>(gain), 8);
    if (info != nullptr) {
        std::size_t left = info->bits();
        for (const std::uint8_t byte : info->bytes()) {
            const auto bits = static_cast<unsigned>(std::min<std::size_t>(left, 8));
            w.put(static_cast<unsigned>(byte) >> (8 - bits), bits);
            left -= bits;
        }
    }
    const unsigned length_bits = layout.short_windows ? 3 : 5;
    const std::size_t escape = (1U << length_bits) - 1;
    for (std::size_t g = 0; g < layout.groups; ++g) {
        for (std::size_t sfb = 0; sfb < per_group;) {
            const int book = d.book[g * per_group + sfb];
            std::size_t length = 1;
            while (sfb + length < per_group && d.book[g * per_group + sfb + length] == book) {
                ++length;
            }
            sfb += length;
            w.put(static_cast<unsigned>(book), 4);
            for (; length >= escape; length -= escape) {
                w.put(static_cast<unsigned>(escape), length_bits);
            }
            w.put(static_cast<unsigned>(length), length_bits);
        }
    }
    int previous = gain;
    for (std::size_t b = 0; b < d.book.size(); ++b) {
        if (d.book[b] != kZeroBook) {
            const int sf = d.sf[b] >= 0 ? d.sf[b] : previous;
            put_code(w, tables::kScaleFactor[static_cast<std::size_t>(sf - previous + 60)]);
            previous = sf;
        }
    }
    if (c.tns.order == 0) {
        w.put(0, 3);  // no pulse, TNS or gain control data
    } else {
        w.put(1, 2);  // no pulse data, TNS data
        tns::write(w, c.tns);
        w.put(0, 1);  // no gain control data
    }
    write_spectrum(w, c, layout, d);
}

// Threshold in quiet (the usual approximation by Terhardt) in dB of sound pressure.
inline double quiet_threshold_db(double hz) {
    const double k = std::max(hz, 20.0) / 1000.0;
    return 3.64 * std::pow(k, -0.8) - 6.5 * std::exp(-0.6 * (k - 3.3) * (k - 3.3)) + 0.001 * k * k * k * k;
}

inline double bark(double hz) { return 13.0 * std::atan(0.00076 * hz) + 3.5 * std::atan((hz / 7500.0) * (hz / 7500.0)); }

}  // namespace detail

struct Settings {
    unsigned sample_rate = 48000;  // 48000 or 32000
    unsigned channels = 2;         // 1 or 2
    unsigned bitrate_kbps = 128;   // of the sub-channel or of the access units; sets the audio bandwidth
    bool sbr_core = false;         // the core under spectral band replication: 24000, up to cutoff_hz
    double cutoff_hz = 0.0;        // of the core under spectral band replication
    bool mid_side = true;          // sum and difference coding of two channels where it is cheaper
    bool improved = true;          // the second psychoacoustic model; false: the first one, as before
    bool tuned = false;            // on top of the second one, not judged by listening: off unless asked for
    bool tns = false;              // temporal noise shaping of long windows, off unless asked for
};

inline std::string validate(const Settings& s) {
    if (s.sbr_core ? s.sample_rate != 24000 && s.sample_rate != 16000 : s.sample_rate != 48000 && s.sample_rate != 32000) {
        return "the AAC encoder takes 48000 or 32000 samples per second";
    }
    if (s.channels < 1 || s.channels > 2) {
        return "the AAC encoder takes one or two channels";
    }
    if (s.bitrate_kbps < 8 || s.bitrate_kbps > 384) {
        return "the AAC encoder takes 8 to 384 kbit/s";
    }
    return std::string();
}

// One frame after the filter bank and the model, waiting for its number of bytes.
struct Analysed {
    WindowSequence sequence = WindowSequence::OnlyLong;
    detail::Layout layout;
    std::array<detail::Channel, 2> channel;
    std::vector<bool> mid_side;
    unsigned channels = 2;
    BitWriter extension;  // what follows the channel element: the SBR data, or nothing
};

class Encoder {
public:
    explicit Encoder(const Settings& settings = Settings{}) : settings_(settings) {
        const double per_channel = static_cast<double>(settings.bitrate_kbps) / settings.channels;
        cutoff_hz_ = per_channel >= 80 ? 20000.0 : per_channel >= 64 ? 18000.0 : per_channel >= 48 ? 16000.0
                     : per_channel >= 32 ? 14000.0 : per_channel >= 24 ? 11000.0 : 8000.0;
        if (settings.sbr_core) {
            cutoff_hz_ = settings.cutoff_hz;
        }
    }

    // Takes 960 samples per channel, interleaved, between -1 and +1, and returns the analysis of the frame that is due: a
    // decoder gives back the input 1920 samples late. Missing or not finite samples count as silence.
    Analysed analyse(const float* pcm) {
        const unsigned channels = settings_.channels;
        std::array<std::vector<double>, 2> segment;
        std::vector<double> sum(kFrameSamples, 0.0);
        for (unsigned c = 0; c < channels; ++c) {
            segment[c].resize(kFrameSamples);
            for (std::size_t n = 0; n < kFrameSamples; ++n) {
                const float v = pcm[n * channels + c];
                const double clean = std::isfinite(v) ? std::clamp(static_cast<double>(v), -1.0, 1.0) : 0.0;
                segment[c][n] = clean * 32767.0;
                sum[n] += clean / channels;
            }
        }
        Analysed out;
        out.channels = channels;
        out.sequence = switcher_.push(sum);
        out.layout = layout_of(out.sequence);
        for (unsigned c = 0; c < channels; ++c) {
            const std::vector<double> x = bank_[c].process(held_[c], out.sequence, WindowShape::Sine);
            out.channel[c].x = reorder(x, out.layout);
            held_[c] = segment[c];
        }
        const std::size_t bands = out.layout.start.size() - 1;
        for (unsigned c = 0; c < channels; ++c) {
            out.channel[c].mask = mask_of(out.channel[c].x, out.layout, c);
            out.channel[c].match_energy = settings_.improved;
        }
        if (settings_.tns && !out.layout.short_windows) {
            shape_noise(out, sum);
        }
        previous_ = std::move(sum);
        out.mid_side.assign(bands, false);
        if (channels == 2 && settings_.mid_side) {
            join(out);
        }
        for (unsigned c = 0; c < channels; ++c) {
            out.channel[c].power.resize(out.channel[c].x.size());
            for (std::size_t i = 0; i < out.channel[c].x.size(); ++i) {
                const double a = std::abs(out.channel[c].x[i]);
                out.channel[c].power[i] = std::sqrt(a * std::sqrt(a));
            }
            detail::prepare(out.channel[c], out.layout);
        }
        return out;
    }

    // The channel element of a frame with the allowed noise `noise_db` above (or below) the masking model.
    static BitWriter element(const Analysed& a, double noise_db) {
        BitWriter w;
        write_element(w, a, noise_db);
        sbr::detail::append(w, a.extension);
        return w;
    }

    // The number of bits of element(), without writing it.
    static std::size_t element_bits(const Analysed& a, double noise_db) {
        detail::BitCounter w;
        write_element(w, a, noise_db);
        return w.used + a.extension.bits();
    }

private:
    template <class Writer>
    static void write_element(Writer& w, const Analysed& a, double noise_db) {
        const double factor = std::pow(10.0, noise_db / 10.0);
        const detail::Layout& layout = a.layout;
        BitWriter info;
        info.put(0, 1);  // ics_reserved_bit
        info.put(static_cast<unsigned>(a.sequence), 2);
        info.put(0, 1);  // window_shape: sine
        if (layout.short_windows) {
            info.put(layout.max_sfb, 4);
            info.put(0x55, 7);  // scale_factor_grouping: four groups of two windows
        } else {
            info.put(layout.max_sfb, 6);
            info.put(0, 1);  // predictor_data_present
        }
        w.put(a.channels == 2 ? kIdCpe : kIdSce, 3);
        w.put(0, 4);  // element_instance_tag
        if (a.channels == 1) {
            detail::write_channel(w, a.channel[0], layout, detail::quantise_channel(a.channel[0], layout, factor), &info);
            return;
        }
        w.put(1, 1);  // common_window
        std::size_t left = info.bits();
        for (const std::uint8_t byte : info.bytes()) {
            const auto bits = static_cast<unsigned>(std::min<std::size_t>(left, 8));
            w.put(static_cast<unsigned>(byte) >> (8 - bits), bits);
            left -= bits;
        }
        const bool any = std::find(a.mid_side.begin(), a.mid_side.end(), true) != a.mid_side.end();
        w.put(any ? 1U : 0U, 2);  // ms_mask_present
        for (std::size_t b = 0; any && b < a.mid_side.size(); ++b) {
            w.put(a.mid_side[b] ? 1U : 0U, 1);
        }
        for (unsigned c = 0; c < 2; ++c) {
            detail::write_channel(w, a.channel[c], layout, detail::quantise_channel(a.channel[c], layout, factor), nullptr);
        }
    }

    detail::Layout layout_of(WindowSequence sequence) const {
        detail::Layout out;
        out.short_windows = sequence == WindowSequence::EightShort;
        out.groups = out.short_windows ? 4 : 1;
        const double lines = out.short_windows ? kShortSamples : kFrameSamples;
        const double limit = std::min(cutoff_hz_ / (settings_.sample_rate / 2.0), 1.0) * lines;
        const std::uint16_t* bands = band_limits(out.short_windows);
        const std::size_t count = band_count(out.short_windows);
        while (out.max_sfb < count && bands[out.max_sfb] < limit) {
            ++out.max_sfb;
        }
        const std::size_t windows = out.short_windows ? 2 : 1;  // in each group
        std::size_t at = 0;
        out.start.push_back(0);
        for (unsigned g = 0; g < out.groups; ++g) {
            for (unsigned sfb = 0; sfb < out.max_sfb; ++sfb) {
                at += static_cast<std::size_t>(bands[sfb + 1] - bands[sfb]) * windows;
                out.start.push_back(at);
            }
        }
        return out;
    }

    std::size_t band_count(bool short_windows) const {
        if (settings_.sbr_core && settings_.sample_rate == 16000) {
            return (short_windows ? kShortBands16.size() : kLongBands16.size()) - 1;
        }
        if (settings_.sbr_core) {
            return (short_windows ? kShortBands24.size() : kLongBands24.size()) - 1;
        }
        return (short_windows ? kShortBands.size() : kLongBands.size()) - 1;
    }

    const std::uint16_t* band_limits(bool short_windows) const {
        if (settings_.sbr_core && settings_.sample_rate == 16000) {
            return short_windows ? kShortBands16.data() : kLongBands16.data();
        }
        if (settings_.sbr_core) {
            return short_windows ? kShortBands24.data() : kLongBands24.data();
        }
        return short_windows ? kShortBands.data() : kLongBands.data();
    }

    std::vector<double> reorder(const std::vector<double>& x, const detail::Layout& layout) const {
        const std::uint16_t* limits = band_limits(true);
        if (!layout.short_windows) {
            return std::vector<double>(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(layout.start.back()));
        }
        std::vector<double> out;
        out.reserve(layout.start.back());
        for (std::size_t g = 0; g < layout.groups; ++g) {
            for (std::size_t sfb = 0; sfb < layout.max_sfb; ++sfb) {
                for (std::size_t window = 2 * g; window < 2 * g + 2; ++window) {
                    for (std::size_t line = limits[sfb]; line < limits[sfb + 1]; ++line) {
                        out.push_back(x[window * kShortSamples + line]);
                    }
                }
            }
        }
        return out;
    }

    // What the masking takes from the layout alone: how much of band `other` reaches band `sfb` of the same group, and the
    // threshold in quiet of each band. There are two layouts, long and short windows.
    struct Spreading {
        std::vector<double> weight;  // per_group * per_group
        std::vector<double> quiet;
    };

    const Spreading& spreading(const detail::Layout& layout) {
        Spreading& out = spreading_[layout.short_windows ? 1 : 0];
        const std::size_t per_group = layout.max_sfb;
        if (out.quiet.size() == per_group) {
            return out;
        }
        const double lines = layout.short_windows ? kShortSamples : kFrameSamples;
        const std::uint16_t* limits = band_limits(layout.short_windows);
        std::vector<double> z(per_group);
        std::vector<double> hz(per_group);
        for (std::size_t sfb = 0; sfb < per_group; ++sfb) {
            hz[sfb] = 0.25 * (limits[sfb] + limits[sfb + 1]) * settings_.sample_rate / lines;
            z[sfb] = detail::bark(hz[sfb]);
        }
        const double windows = layout.short_windows ? 2.0 : 1.0;
        out.weight.assign(per_group * per_group, 0.0);
        out.quiet.assign(per_group, 0.0);
        for (std::size_t sfb = 0; sfb < per_group; ++sfb) {
            for (std::size_t other = 0; other < per_group; ++other) {
                const double distance = z[sfb] - z[other];
                // How fast the masking falls towards higher and towards lower frequencies, in dB a Bark.
                const double up = settings_.tuned ? 5.0 : settings_.improved ? 6.0 : 15.0;
                const double db = distance >= 0 ? up * distance : -30.0 * distance;
                out.weight[sfb * per_group + other] = std::pow(10.0, -db / 10.0);
            }
            // A full scale sine has an energy near 1e15 in these coefficients and stands for 96 dB.
            const double line_count = static_cast<double>(layout.start[sfb + 1] - layout.start[sfb]) / windows;
            // The tuned model takes the listening level higher: its threshold in quiet lies 15 dB lower.
            out.quiet[sfb] = (settings_.tuned ? 0.03 : 1.0) * std::pow(10.0, (detail::quiet_threshold_db(hz[sfb]) - 96.0) / 10.0) *
                             (layout.short_windows ? 1.5e13 : 1e15) * windows * std::max(1.0, line_count / 16.0);
        }
        return out;
    }

    // The noise each band can hide: its neighbourhood spread over the Bark scale, lowered more for tones than for noise,
    // never below the threshold in quiet; in long blocks it may at most double from one frame to the next (pre-echo).
    std::vector<double> mask_of(const std::vector<double>& x, const detail::Layout& layout, unsigned channel) {
        const std::size_t bands = layout.start.size() - 1;
        const std::size_t per_group = layout.max_sfb;
        std::vector<double> energy(bands, 0.0);
        std::vector<double> offset(bands, 0.0);
        std::vector<double> mask(bands, 0.0);
        const Spreading& shape = spreading(layout);
        for (std::size_t b = 0; b < bands; ++b) {
            double sum = 0.0;
            double logs = 0.0;
            const std::size_t size = layout.start[b + 1] - layout.start[b];
            for (std::size_t i = layout.start[b]; i < layout.start[b + 1]; ++i) {
                sum += x[i] * x[i];
                logs += std::log(x[i] * x[i] + 1.0);
            }
            energy[b] = sum;
            // Spectral flatness: 0 dB for noise, far below for a tone.
            const double flatness = 10.0 / std::log(10.0) * (logs / size - std::log(sum / size + 1.0));
            const double tone = std::clamp(flatness / -25.0, 0.0, 1.0);
            offset[b] = 9.0 + 12.0 * tone;
        }
        for (std::size_t g = 0; g < layout.groups; ++g) {
            for (std::size_t sfb = 0; sfb < per_group; ++sfb) {
                const std::size_t b = g * per_group + sfb;
                double spread = 0.0;
                for (std::size_t other = 0; other < per_group; ++other) {
                    spread += energy[g * per_group + other] * shape.weight[sfb * per_group + other];
                }
                mask[b] = std::max(spread * std::pow(10.0, -offset[b] / 10.0), shape.quiet[sfb]);
            }
        }
        std::vector<double>& last = last_mask_[channel];
        if (!layout.short_windows) {
            const std::vector<double> free_mask = mask;
            for (std::size_t b = 0; b < bands && last.size() == bands; ++b) {
                mask[b] = std::min(mask[b], 2.0 * last[b]);
            }
            last = free_mask;
        } else {
            last.clear();
        }
        return mask;
    }

    // Temporal noise shaping of the channels of a long frame. `sum` is the new half of the window. The filter of a decoder
    // gives the noise more energy, so the noise allowed to what is left of the spectrum is that much less.
    void shape_noise(Analysed& a, const std::vector<double>& sum) const {
        std::vector<double> window = previous_;
        window.insert(window.end(), sum.begin(), sum.end());
        if (tns::peakiness(window.data(), window.size()) < tns::kLeastPeakiness) {
            return;
        }
        const std::uint16_t* limits = band_limits(false);
        const std::size_t count = band_count(false);
        std::size_t first = 0;
        while (first < count && limits[first] * settings_.sample_rate / (2.0 * kFrameSamples) < tns::kStartHz) {
            ++first;
        }
        // The highest band a decoder filters in AAC LC, by sample rate.
        const std::size_t most = settings_.sample_rate >= 48000 ? 40 : settings_.sample_rate >= 32000 ? 51
                                 : settings_.sample_rate >= 22050 ? 46 : 42;
        const std::size_t end = std::min({most, static_cast<std::size_t>(a.layout.max_sfb), count});
        if (first >= end) {
            return;
        }
        for (unsigned c = 0; c < a.channels; ++c) {
            detail::Channel& channel = a.channel[c];
            channel.tns = tns::shape(channel.x, limits[first], limits[end], static_cast<unsigned>(count - first));
            if (channel.tns.order == 0) {
                continue;
            }
            const double gain = std::max(1.0, tns::noise_gain(tns::prediction_of(channel.tns), channel.tns.order));
            for (std::size_t b = first; b < end; ++b) {
                channel.mask[b] /= gain;
            }
        }
    }

    // Mid/side for the bands where the two channels are alike: the noise of each half gets half of the smaller mask.
    static void join(Analysed& a) {
        detail::Channel& left = a.channel[0];
        detail::Channel& right = a.channel[1];
        for (std::size_t b = 0; b + 1 < a.layout.start.size(); ++b) {
            double l = 0.0;
            double r = 0.0;
            double m = 0.0;
            double s = 0.0;
            for (std::size_t i = a.layout.start[b]; i < a.layout.start[b + 1]; ++i) {
                const double mid = 0.5 * (left.x[i] + right.x[i]);
                const double side = 0.5 * (left.x[i] - right.x[i]);
                l += left.x[i] * left.x[i];
                r += right.x[i] * right.x[i];
                m += mid * mid;
                s += side * side;
            }
            if (m * s < 0.25 * l * r) {
                a.mid_side[b] = true;
                for (std::size_t i = a.layout.start[b]; i < a.layout.start[b + 1]; ++i) {
                    const double mid = 0.5 * (left.x[i] + right.x[i]);
                    const double side = 0.5 * (left.x[i] - right.x[i]);
                    left.x[i] = mid;
                    right.x[i] = side;
                }
                const double mask = 0.5 * std::min(left.mask[b], right.mask[b]);
                left.mask[b] = mask;
                right.mask[b] = mask;
            }
        }
    }

    Settings settings_;
    double cutoff_hz_ = 20000.0;
    BlockSwitcher switcher_;
    std::array<Analysis, 2> bank_;
    std::array<std::vector<double>, 2> held_{std::vector<double>(kFrameSamples, 0.0), std::vector<double>(kFrameSamples, 0.0)};
    std::array<std::vector<double>, 2> last_mask_;
    std::array<Spreading, 2> spreading_;
    std::vector<double> previous_ = std::vector<double>(kFrameSamples, 0.0);  // the sum of the frame before
};

namespace detail {

constexpr double kQuietest = -30.0;  // dB relative to the model
constexpr double kLoudest = 120.0;

// The data before the channel element (the PAD), the element, fill and the end, in exactly `size` bytes; empty when it does
// not fit.
inline std::vector<std::uint8_t> pack_unit(const std::vector<std::uint8_t>& before, const BitWriter& element, std::size_t size) {
    BitWriter w;
    for (const std::uint8_t byte : before) {
        w.put(byte, 8);
    }
    std::size_t left = element.bits();
    for (const std::uint8_t byte : element.bytes()) {
        const auto bits = static_cast<unsigned>(std::min<std::size_t>(left, 8));
        w.put(static_cast<unsigned>(byte) >> (8 - bits), bits);
        left -= bits;
    }
    if (size * 8 < w.bits() + 3) {
        return {};
    }
    fill_elements(w, size);
    w.put(kIdEnd, 3);
    return w.bytes();
}

inline std::size_t bytes_of(const std::vector<std::uint8_t>& before, std::size_t element_bits) {
    return before.size() + (element_bits + 3 + 7) / 8;
}

}  // namespace detail

// Codes frames into access units whose sizes add up to `total` bytes: the same allowed noise for all of them, so the bytes go
// where the audio needs them. `before[i]` is put in front of the channel element of unit i (a data_stream_element with PAD,
// or nothing). An empty result means that even silence does not fit.
inline std::vector<std::vector<std::uint8_t>> code_units(const std::vector<Analysed>& frames,
                                                         const std::vector<std::vector<std::uint8_t>>& before, std::size_t total) {
    std::vector<std::vector<std::uint8_t>> out;
    if (frames.empty() || before.size() != frames.size()) {
        return out;
    }
    double low = detail::kQuietest;
    double high = detail::kLoudest;
    for (int step = 0; step < 10; ++step) {
        const double middle = step == 0 ? high : 0.5 * (low + high);
        std::size_t used = 0;
        for (std::size_t i = 0; i < frames.size(); ++i) {
            used += detail::bytes_of(before[i], Encoder::element_bits(frames[i], middle));
        }
        if (used <= total) {
            high = middle;
        } else if (step == 0) {
            return out;
        } else {
            low = middle;
        }
    }
    std::vector<BitWriter> elements;
    elements.reserve(frames.size());
    std::size_t used = 0;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        elements.push_back(Encoder::element(frames[i], high));
        used += detail::bytes_of(before[i], elements[i].bits());
    }
    const std::size_t spare = total - used;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const std::size_t size = detail::bytes_of(before[i], elements[i].bits()) + spare / frames.size() + (i < spare % frames.size() ? 1 : 0);
        out.push_back(detail::pack_unit(before[i], elements[i], size));
    }
    return out;
}

// DAB+ audio super frames of AAC LC from PCM.
class SuperFrameEncoder {
public:
    SuperFrameEncoder() = default;

    // `sbr` codes HE-AAC: the input stays at 48 kHz, the core runs at 24 kHz. `ps` codes HE-AAC v2: the input stays stereo and
    // the core and SBR code one channel. At dabplus::kSbrAlwaysKbps and below SBR is used even when `sbr` is false.
    // `mid_side` false keeps the two sides apart (channel mode stereo); true lets the encoder code sum and difference where
    // that is cheaper (joint stereo).
    std::string configure(unsigned sample_rate, bool stereo, unsigned bitrate_kbps, bool sbr = false, bool ps = false,
                          bool mid_side = true, bool improved = true, bool tuned = false, const CodingTools& tools = CodingTools{}) {
        sbr = sbr || bitrate_kbps <= dabplus::kSbrAlwaysKbps;
        if (ps && (!sbr || !stereo)) {
            return "parametric stereo needs SBR and a stereo input";
        }
        if (ps && bitrate_kbps < 16) {
            return "the bit rate is too low for parametric stereo (16 kbit/s or more)";
        }
        Settings settings{sample_rate, stereo && !ps ? 2U : 1U, bitrate_kbps};
        std::unique_ptr<sbr::Encoder> high;
        if (sbr) {
            if (sample_rate != 48000 && sample_rate != 32000) {
                return "SBR takes 48000 or 32000 samples per second";
            }
            high = std::make_unique<sbr::Encoder>(settings.channels, bitrate_kbps, sample_rate, improved || tuned, tuned, tools);
            settings.sample_rate = sample_rate / 2;
            settings.sbr_core = true;
            settings.cutoff_hz = sbr::crossover_hz(high->header(), sample_rate);
        }
        settings.mid_side = mid_side;
        settings.improved = improved || tuned;
        settings.tuned = tuned;
        settings.tns = tools.tns;
        std::string problem = validate(settings);
        if (!problem.empty()) {
            return problem;
        }
        params_ = dabplus::AudioParams{};
        params_.dac_48k = sample_rate == 48000;
        params_.sbr = sbr;
        params_.stereo = stereo && !ps;
        params_.ps = ps;
        channels_ = stereo ? 2 : 1;
        const std::size_t least = sbr ? 24U * settings.channels : 16U;  // bytes of one access unit
        if (dabplus::au_payload_bytes(params_, bitrate_kbps) < least * dabplus::access_units(params_)) {
            return sbr ? "the bit rate is too low for HE-AAC" : "the bit rate is too low for AAC without SBR";
        }
        sbr_ = std::move(high);
        header_once_ = tools.header_once;
        // The tuned model has the down-mix that keeps opposite phase and, from 40 kbit/s up, twenty bands.
        ps_ = ps ? std::make_unique<ps::Encoder>(tuned && bitrate_kbps >= 40 ? ps::kFineParameterBands : ps::kParameterBands, tuned,
                                                  tools.phase)
                  : nullptr;
        bitrate_ = bitrate_kbps;
        encoder_ = std::make_unique<Encoder>(settings);
        return std::string();
    }

    const dabplus::AudioParams& params() const { return params_; }
    // Samples per channel of one super frame (120 ms).
    std::size_t samples() const { return (params_.sbr ? sbr::kFrame : kFrameSamples) * dabplus::access_units(params_); }

    // `pcm` holds samples() frames, interleaved. `before` is empty or one entry per access unit (see code_units).
    std::string encode(const float* pcm, std::vector<std::vector<std::uint8_t>> before, std::vector<std::uint8_t>& out) {
        if (!encoder_) {
            return "the encoder is not configured";
        }
        const unsigned units = dabplus::access_units(params_);
        before.resize(units);
        std::vector<Analysed> frames;
        const std::size_t channels = channels_;
        for (unsigned i = 0; i < units; ++i) {
            if (sbr_) {
                std::array<float, 2 * sbr::kCoreFrame> core{};
                const float* input = pcm + i * sbr::kFrame * channels;
                std::array<float, sbr::kFrame> mono{};
                BitWriter stereo;
                if (ps_) {
                    stereo = ps::data_of(ps_->process(input, mono.data()), !header_once_ || i == 0);
                    input = mono.data();
                }
                BitWriter extension = sbr_->process(input, core.data(), ps_ ? &stereo : nullptr, !header_once_ || i == 0);
                frames.push_back(encoder_->analyse(core.data()));
                frames.back().extension = std::move(extension);
            } else {
                frames.push_back(encoder_->analyse(pcm + i * kFrameSamples * channels));
            }
        }
        std::vector<std::vector<std::uint8_t>> coded = code_units(frames, before, dabplus::au_payload_bytes(params_, bitrate_));
        if (coded.empty() && sbr_) {
            // The description of an odd high band did not fit: this super frame goes without it, the audio goes on.
            for (Analysed& frame : frames) {
                frame.extension = BitWriter{};
            }
            coded = code_units(frames, before, dabplus::au_payload_bytes(params_, bitrate_));
        }
        std::vector<AccessUnit> aus;
        for (auto& bytes : coded) {
            aus.push_back({std::move(bytes)});
        }
        return dabplus::build_super_frame(params_, bitrate_, aus, out);
    }

private:
    dabplus::AudioParams params_;
    unsigned bitrate_ = 0;
    std::unique_ptr<Encoder> encoder_;
    std::unique_ptr<sbr::Encoder> sbr_;  // null without SBR
    std::unique_ptr<ps::Encoder> ps_;    // null without parametric stereo
    std::size_t channels_ = 2;           // of the input
    bool header_once_ = false;
};

// The encoder behind the codec interface: one access unit of a constant size for each frame.
class AacLcCodec final : public Codec {
public:
    static constexpr const char* kName = "synwave-aac-lc";

    std::string name() const override { return kName; }
    bool test_only() const override { return false; }
    CodecState state() const override { return state_; }

    std::string configure(const CodecConfig& config) override {
        const Settings settings{config.sample_rate_hz, config.channels, config.bitrate_kbps};
        std::string problem = synwave::encoder::validate(config);
        if (problem.empty()) {
            problem = aac::validate(settings);
        }
        if (problem.empty() && config.frame_samples != kFrameSamples) {
            problem = "the AAC encoder takes frames of 960 samples";
        }
        if (!problem.empty()) {
            state_ = CodecState::Failed;
            return problem;
        }
        channels_ = config.channels;
        unit_bytes_ = static_cast<std::size_t>(config.bitrate_kbps) * 1000 * kFrameSamples / 8 / config.sample_rate_hz;
        encoder_ = std::make_unique<Encoder>(settings);
        state_ = CodecState::Ready;
        return std::string();
    }

    std::string encode(const PcmFrame& frame, std::vector<AccessUnit>& out) override {
        if (state_ != CodecState::Ready) {
            return std::string("codec is not ready (") + to_string(state_) + ")";
        }
        if (frame.samples.size() != kFrameSamples * channels_) {
            state_ = CodecState::Failed;
            return "frame has the wrong number of samples";
        }
        std::vector<std::vector<std::uint8_t>> units = code_units({encoder_->analyse(frame.samples.data())}, {{}}, unit_bytes_);
        if (units.empty()) {
            state_ = CodecState::Failed;
            return "the bit rate is too low for one frame";
        }
        out.push_back({std::move(units.front())});
        return std::string();
    }

    // The two frames that are still inside.
    std::string flush(std::vector<AccessUnit>& out) override {
        const PcmFrame silence{std::vector<float>(kFrameSamples * channels_, 0.0F)};
        std::string problem = encode(silence, out);
        return problem.empty() ? encode(silence, out) : problem;
    }

    void reset() override {
        encoder_.reset();
        state_ = CodecState::Unconfigured;
    }

private:
    std::unique_ptr<Encoder> encoder_;
    unsigned channels_ = 2;
    std::size_t unit_bytes_ = 0;
    CodecState state_ = CodecState::Unconfigured;
};

}  // namespace synwave::encoder::aac
