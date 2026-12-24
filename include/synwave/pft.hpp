// =============================================================================
// SYNWAVE - include/synwave/pft.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "synwave/dabplus_superframe.hpp"
#include "synwave/rs.hpp"

namespace synwave::encoder::pft {

// The sending side of the PFT layer (ETSI TS 102 821 clause 7): an AF packet, optionally protected with Reed-Solomon, cut
// into fragments that each fit one datagram. A copy of that part of include/synwave/pft.hpp of SYNWAVE-MUX.

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kMaxTransmitUnit = 16383;  // the payload length field has 14 bits
constexpr unsigned kMaxRecoverable = 5;          // clause 7.2.1 does not recommend more lost fragments than this
constexpr std::size_t kMaxChunks = 256;

struct Options {
    bool fec = false;
    unsigned recoverable = 0;       // m: fragments of one packet that may be lost (needs fec)
    std::size_t mtu = 1400;         // largest datagram, PFT header included
    bool addressed = false;         // add the transport header
    std::uint16_t source = 0;
    std::uint16_t destination = 0xFFFF;  // 0xFFFF is broadcast
};

inline std::size_t header_bytes(bool fec, bool addressed) { return 14U + (fec ? 2U : 0U) + (addressed ? 4U : 0U); }

// An empty string when the options are usable, otherwise the first problem found.
inline std::string validate(const Options& o) {
    if (o.mtu < 32 || o.mtu > kMaxTransmitUnit) {
        return "the transmit unit must be between 32 and 16383 bytes";
    }
    if (o.recoverable > kMaxRecoverable) {
        return "at most 5 lost fragments can be asked for";
    }
    if (o.recoverable > 0 && !o.fec) {
        return "recovering lost fragments needs the FEC";
    }
    return std::string();
}

namespace detail {

inline void put16(Bytes& out, std::size_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

inline void put24(Bytes& out, std::size_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFU));
    put16(out, value);
}

inline std::size_t get16(const std::uint8_t* p) { return (static_cast<std::size_t>(p[0]) << 8) | p[1]; }
inline std::size_t get24(const std::uint8_t* p) { return (static_cast<std::size_t>(p[0]) << 16) | get16(p + 1); }

inline std::size_t ceil_div(std::size_t a, std::size_t b) { return (a + b - 1) / b; }

}  // namespace detail

// Turns one AF packet into its fragments, in the order of their index. An empty result means the packet or the options
// cannot be used (see validate).
inline std::vector<Bytes> fragment(const Options& o, const Bytes& packet, std::uint16_t pseq) {
    if (!validate(o).empty() || packet.empty() || packet.size() > 65535U + 12U) {
        return {};
    }
    const std::size_t room = o.mtu - header_bytes(o.fec, o.addressed);
    std::size_t k = 0;
    std::size_t padding = 0;
    std::size_t size = 0;  // s: payload of each fragment
    std::size_t count = 0;
    Bytes body;  // what is cut into fragments
    if (o.fec) {
        const std::size_t chunks = detail::ceil_div(packet.size(), rs::kData);
        k = detail::ceil_div(packet.size(), chunks);
        padding = chunks * k - packet.size();
        if (padding > 255) {
            return {};
        }
        Bytes block = packet;
        block.resize(chunks * k, 0);
        Bytes protected_block;
        protected_block.reserve(chunks * (k + rs::kParity));
        for (std::size_t c = 0; c < chunks; ++c) {
            const std::uint8_t* data = block.data() + c * k;
            std::uint8_t parity[rs::kParity];
            rs::encode(data, k, parity);
            protected_block.insert(protected_block.end(), data, data + k);
            protected_block.insert(protected_block.end(), parity, parity + rs::kParity);
        }
        std::size_t largest = room;
        if (o.recoverable > 0) {
            largest = std::min(largest, chunks * (rs::kParity / o.recoverable));
        }
        count = detail::ceil_div(protected_block.size(), largest);
        size = detail::ceil_div(protected_block.size(), count);
        // Interleaving: written by rows of `count` bytes, read by columns; the empty end of the last row is zero.
        protected_block.resize(count * size, 0);
        body.resize(count * size);
        for (std::size_t i = 0; i < count; ++i) {
            for (std::size_t row = 0; row < size; ++row) {
                body[i * size + row] = protected_block[row * count + i];
            }
        }
    } else {
        size = detail::ceil_div(packet.size(), detail::ceil_div(packet.size(), room));
        count = detail::ceil_div(packet.size(), size);  // never an empty last fragment
        body = packet;
    }
    std::vector<Bytes> out;
    out.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const std::size_t begin = index * size;
        const std::size_t length = std::min(size, body.size() - begin);
        Bytes f = {'P', 'F'};
        detail::put16(f, pseq);
        detail::put24(f, index);
        detail::put24(f, count);
        detail::put16(f, (o.fec ? 0x8000U : 0U) | (o.addressed ? 0x4000U : 0U) | length);
        if (o.fec) {
            f.push_back(static_cast<std::uint8_t>(k));
            f.push_back(static_cast<std::uint8_t>(padding));
        }
        if (o.addressed) {
            detail::put16(f, o.source);
            detail::put16(f, o.destination);
        }
        detail::put16(f, dabplus::au_crc(f.data(), f.size()));
        f.insert(f.end(), body.begin() + static_cast<std::ptrdiff_t>(begin),
                 body.begin() + static_cast<std::ptrdiff_t>(begin + length));
        out.push_back(std::move(f));
    }
    return out;
}

}  // namespace synwave::encoder::pft
