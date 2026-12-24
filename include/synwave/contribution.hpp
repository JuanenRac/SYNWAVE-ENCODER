// =============================================================================
// SYNWAVE - include/synwave/contribution.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "synwave/dabplus_superframe.hpp"
#include "synwave/pft.hpp"

namespace synwave::encoder::contribution {

// The way of a DAB+ stream to the multiplexer: each logical frame of 24 ms as an EDI AF packet (ETSI TS 102 821) with one
// stream item (ETSI TS 102 693), either with the DETI items of a multiplex or with the DSTI items of a single stream (STI-D),
// with or without a time stamp. It goes over a TCP connection that this side opens, or as UDP datagrams, whole or cut into
// PFT fragments with or without Reed-Solomon. Also the non-blocking TCP listener that takes PCM for the FM path. Addresses
// are numbers only. Nothing is opened unless the configuration asks for it.

using Bytes = std::vector<std::uint8_t>;

// ATST: when the frame is to be on air (ETSI TS 102 693).
struct Timestamp {
    std::uint8_t utco = 0;      // TAI - UTC - 32
    std::uint32_t seconds = 0;  // since 2000-01-01, with UTCO added
    std::uint32_t tsta = 0;     // 1/16384000 s within the second
};

// The time stamp of the instant `unix_ms` (milliseconds since 1970, UTC) with `tai_utc` seconds between TAI and UTC.
inline Timestamp timestamp_of(std::int64_t unix_ms, unsigned tai_utc) {
    constexpr std::int64_t kUnix2000 = 946684800;
    Timestamp t;
    t.utco = static_cast<std::uint8_t>(tai_utc - 32);
    t.seconds = static_cast<std::uint32_t>(unix_ms / 1000 - kUnix2000 + t.utco);
    t.tsta = static_cast<std::uint32_t>((unix_ms % 1000) * 16384);
    return t;
}

struct AfOptions {
    bool dsti = false;
    std::optional<Timestamp> time;
};

// The AF packet of one logical frame. `count` numbers the frames; `data` is bit rate times 3 bytes.
inline Bytes af_packet(std::uint64_t count, unsigned scid, const Bytes& data, const AfOptions& options = {}) {
    Bytes payload;
    const auto put16 = [](Bytes& out, std::size_t value) {
        out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFU));
        out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    };
    const auto tag = [&](const std::string& name, const Bytes& value) {
        payload.insert(payload.end(), name.begin(), name.end());
        put16(payload, (value.size() * 8) >> 16);
        put16(payload, value.size() * 8);
        payload.insert(payload.end(), value.begin(), value.end());
    };
    const auto put_time = [&](Bytes& out) {
        const Timestamp& t = *options.time;
        out.push_back(t.utco);
        put16(out, t.seconds >> 16);
        put16(out, t.seconds);
        out.push_back(static_cast<std::uint8_t>((t.tsta >> 16) & 0xFFU));
        put16(out, t.tsta);
    };
    const unsigned frame = static_cast<unsigned>(count % 5000);
    const unsigned counter = ((frame / 250U) << 8) | (frame % 250U);
    if (options.dsti) {
        tag("*ptr", {'D', 'S', 'T', 'I', 0, 0, 0, 0});
        Bytes dsti;
        put16(dsti, counter | (options.time ? 0x4000U : 0U));  // no STI header and no RFAD
        if (options.time) {
            put_time(dsti);
        }
        tag("dsti", dsti);
        // ISTC: stream type 0, the sub-channel number as the stream identifier.
        Bytes stream = {0, 0, static_cast<std::uint8_t>(scid & 0x3FU)};
        stream.insert(stream.end(), data.begin(), data.end());
        tag(std::string{'s', 's', 0, 1}, stream);
    } else {
        tag("*ptr", {'D', 'E', 'T', 'I', 0, 0, 0, 0});
        Bytes deti;
        put16(deti, counter | (options.time ? 0x8000U : 0U));  // no FIC
        deti.push_back(0xFF);                                  // STAT: no error
        deti.push_back(static_cast<std::uint8_t>((1U << 6) | ((frame % 8U) << 3)));
        put16(deti, 0xFFFF);
        if (options.time) {
            put_time(deti);
        }
        tag("deti", deti);
        Bytes stream = {static_cast<std::uint8_t>((scid & 0x3FU) << 2), 0, 0};
        stream.insert(stream.end(), data.begin(), data.end());
        tag(std::string{'e', 's', 't', 1}, stream);
    }

    Bytes out = {'A', 'F'};
    put16(out, payload.size() >> 16);
    put16(out, payload.size());
    put16(out, static_cast<std::size_t>(count));
    out.push_back(0x90);  // CRC present, version 1.0
    out.push_back('T');
    out.insert(out.end(), payload.begin(), payload.end());
    put16(out, dabplus::au_crc(out.data(), out.size()));  // the AF layer uses the same CRC-16
    return out;
}

#ifdef _WIN32
using Handle = SOCKET;
constexpr Handle kNone = INVALID_SOCKET;
#else
using Handle = int;
constexpr Handle kNone = -1;
#endif

struct Endpoint {
    std::string address;
    unsigned long port = 0;
};

inline bool to_address(const Endpoint& endpoint, sockaddr_in& out) {
    out = sockaddr_in{};
    out.sin_family = AF_INET;
    out.sin_port = htons(static_cast<std::uint16_t>(endpoint.port));
    return endpoint.port <= 65535 && inet_pton(AF_INET, endpoint.address.c_str(), &out.sin_addr) == 1;
}

// "a.b.c.d:port"
inline bool parse_endpoint(std::string_view text, Endpoint& out) {
    const std::size_t colon = text.rfind(':');
    if (colon == std::string_view::npos || colon + 1 == text.size() || text.size() - colon > 6) {
        return false;
    }
    unsigned long port = 0;
    for (const char c : text.substr(colon + 1)) {
        if (c < '0' || c > '9') {
            return false;
        }
        port = port * 10 + static_cast<unsigned long>(c - '0');
    }
    out = Endpoint{std::string(text.substr(0, colon)), port};
    sockaddr_in ignored{};
    return to_address(out, ignored);
}

namespace detail {

// Starts the socket library where one has to be started.
inline bool tcp_socket_ready() {
#ifdef _WIN32
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
#else
    return true;
#endif
}

inline void non_blocking(Handle handle) {
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(handle, FIONBIO, &on);
#else
    fcntl(handle, F_SETFL, fcntl(handle, F_GETFL, 0) | O_NONBLOCK);
#endif
}

inline Handle tcp_socket() {
    if (!tcp_socket_ready()) {
        return kNone;
    }
    const Handle handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (handle != kNone) {
        non_blocking(handle);
    }
    return handle;
}

inline void shut(Handle& handle) {
    if (handle != kNone) {
#ifdef _WIN32
        closesocket(handle);
#else
        close(handle);
#endif
        handle = kNone;
    }
}

inline bool would_block() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == EINPROGRESS;
#endif
}

inline bool writable(Handle handle) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(handle, &set);
    timeval now{};
    return select(static_cast<int>(handle) + 1, nullptr, &set, nullptr, &now) > 0;
}

}  // namespace detail

// The connection to the multiplexer. It never blocks: while there is no connection it keeps the last `kQueue` packets and
// drops older ones, and it tries again after a pause that doubles up to five seconds.
class TcpSender {
public:
    static constexpr std::size_t kQueue = 64;

    TcpSender() = default;
    TcpSender(const TcpSender&) = delete;
    TcpSender& operator=(const TcpSender&) = delete;
    ~TcpSender() { close(); }

    bool open(const Endpoint& endpoint) {
        close();
        enabled_ = to_address(endpoint, target_);
        return enabled_;
    }

    void send(const Bytes& packet, std::int64_t now_ms) {
        if (!enabled_) {
            return;
        }
        queue_.push_back(packet);
        if (queue_.size() > kQueue) {
            queue_.pop_front();
            sent_of_front_ = 0;
            ++dropped_;
        }
        flush(now_ms);
    }

    void flush(std::int64_t now_ms) {
        if (handle_ == kNone) {
            if (!enabled_ || now_ms < retry_ms_) {
                return;
            }
            retry_ms_ = now_ms + pause_ms_;
            pause_ms_ = std::min<std::int64_t>(pause_ms_ * 2, 5000);
            handle_ = detail::tcp_socket();
            if (handle_ == kNone) {
                return;
            }
            if (connect(handle_, reinterpret_cast<const sockaddr*>(&target_), sizeof(target_)) != 0 && !detail::would_block()) {
#ifdef _WIN32
                if (WSAGetLastError() != WSAEWOULDBLOCK) {
                    detail::shut(handle_);
                    return;
                }
#else
                detail::shut(handle_);
                return;
#endif
            }
            connected_ = false;
            sent_of_front_ = 0;
        }
        if (!detail::writable(handle_)) {
            return;
        }
        while (!queue_.empty()) {
            const Bytes& front = queue_.front();
#ifdef _WIN32
            const long sent = ::send(handle_, reinterpret_cast<const char*>(front.data()) + sent_of_front_,
                                     static_cast<int>(front.size() - sent_of_front_), 0);
#else
            const long sent = static_cast<long>(::send(handle_, front.data() + sent_of_front_, front.size() - sent_of_front_, MSG_NOSIGNAL));
#endif
            if (sent < 0) {
                if (!detail::would_block()) {
                    detail::shut(handle_);
                    connected_ = false;
                }
                return;
            }
            if (!connected_) {
                connected_ = true;
                ++connections_;
                pause_ms_ = 100;
            }
            sent_of_front_ += static_cast<std::size_t>(sent);
            if (sent_of_front_ == front.size()) {
                queue_.pop_front();
                sent_of_front_ = 0;
            }
        }
    }

    bool connected() const { return connected_; }
    std::size_t connections() const { return connections_; }
    std::size_t dropped() const { return dropped_; }

    void close() {
        detail::shut(handle_);
        queue_.clear();
        connected_ = false;
        enabled_ = false;
    }

private:
    Handle handle_ = kNone;
    sockaddr_in target_{};
    std::deque<Bytes> queue_;
    std::size_t sent_of_front_ = 0;
    std::int64_t retry_ms_ = 0;
    std::int64_t pause_ms_ = 100;
    bool enabled_ = false;
    bool connected_ = false;
    std::size_t connections_ = 0;
    std::size_t dropped_ = 0;
};

// AF packets as UDP datagrams to one address, unicast or multicast: each packet whole, or as PFT fragments.
class UdpSender {
public:
    UdpSender() = default;
    UdpSender(const UdpSender&) = delete;
    UdpSender& operator=(const UdpSender&) = delete;
    ~UdpSender() { detail::shut(handle_); }

    bool open(const Endpoint& endpoint, const std::optional<pft::Options>& fragments) {
        detail::shut(handle_);
        if (!to_address(endpoint, target_) || !detail::tcp_socket_ready()) {
            return false;
        }
        handle_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (handle_ == kNone) {
            return false;
        }
        detail::non_blocking(handle_);
        fragments_ = fragments;
        return true;
    }

    void send(const Bytes& packet) {
        if (handle_ == kNone) {
            return;
        }
        if (!fragments_) {
            datagram(packet);
            return;
        }
        for (const Bytes& fragment : pft::fragment(*fragments_, packet, sequence_)) {
            datagram(fragment);
        }
        ++sequence_;
    }

    std::size_t dropped() const { return dropped_; }  // datagrams the system did not take

private:
    void datagram(const Bytes& data) {
        const long sent = static_cast<long>(sendto(handle_, reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()), 0,
                                                   reinterpret_cast<const sockaddr*>(&target_), sizeof(target_)));
        dropped_ += sent == static_cast<long>(data.size()) ? 0U : 1U;
    }

    Handle handle_ = kNone;
    sockaddr_in target_{};
    std::optional<pft::Options> fragments_;
    std::uint16_t sequence_ = 0;
    std::size_t dropped_ = 0;
};

// Listens for one source of bytes; a new connection replaces the old one.
class TcpListener {
public:
    TcpListener() = default;
    TcpListener(const TcpListener&) = delete;
    TcpListener& operator=(const TcpListener&) = delete;
    ~TcpListener() {
        detail::shut(client_);
        detail::shut(server_);
    }

    bool open(const Endpoint& endpoint) {
        sockaddr_in local{};
        if (!to_address(endpoint, local)) {
            return false;
        }
        server_ = detail::tcp_socket();
        if (server_ == kNone) {
            return false;
        }
        const int on = 1;
        setsockopt(server_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
        if (bind(server_, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0 || listen(server_, 2) != 0) {
            detail::shut(server_);
            return false;
        }
        return true;
    }

    // Appends what has arrived, while `out` holds less than `limit` bytes.
    void poll(Bytes& out, std::size_t limit) {
        if (server_ == kNone) {
            return;
        }
        Handle next = accept(server_, nullptr, nullptr);
        if (next != kNone) {
            detail::shut(client_);
            client_ = next;
#ifdef _WIN32
            u_long on = 1;
            ioctlsocket(client_, FIONBIO, &on);
#else
            fcntl(client_, F_SETFL, fcntl(client_, F_GETFL, 0) | O_NONBLOCK);
#endif
        }
        char buffer[4096];
        while (client_ != kNone && out.size() < limit) {
            const long got = static_cast<long>(recv(client_, buffer, sizeof(buffer), 0));
            if (got > 0) {
                out.insert(out.end(), buffer, buffer + got);
            } else {
                if (got == 0 || !detail::would_block()) {
                    detail::shut(client_);
                }
                break;
            }
        }
    }

private:
    Handle server_ = kNone;
    Handle client_ = kNone;
};

}  // namespace synwave::encoder::contribution
