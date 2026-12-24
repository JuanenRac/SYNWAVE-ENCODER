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

namespace synwave::encoder::contribution {

// The way of a DAB+ stream to the multiplexer: each logical frame of 24 ms as an EDI AF packet with a DETI item and one
// sub-channel item (ETSI TS 102 693), over a TCP connection that this side opens. Also the non-blocking TCP listener that
// takes PCM for the FM path. Addresses are numbers only. Nothing is opened unless the configuration asks for it.

using Bytes = std::vector<std::uint8_t>;

// The AF packet of one logical frame. `count` numbers the frames; `data` is bit rate times 3 bytes.
inline Bytes af_packet(std::uint64_t count, unsigned scid, const Bytes& data) {
    Bytes payload;
    const auto put16 = [](Bytes& out, std::size_t value) {
        out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFU));
        out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    };
    const auto tag = [&](const char* name, const Bytes& value) {
        payload.insert(payload.end(), name, name + 4);
        put16(payload, (value.size() * 8) >> 16);
        put16(payload, value.size() * 8);
        payload.insert(payload.end(), value.begin(), value.end());
    };
    tag("*ptr", {'D', 'E', 'T', 'I', 0, 0, 0, 0});
    const unsigned frame = static_cast<unsigned>(count % 5000);
    Bytes deti;
    put16(deti, ((frame / 250U) << 8) | (frame % 250U));  // no FIC and no time stamp
    deti.push_back(0xFF);                                  // STAT: no error
    deti.push_back(static_cast<std::uint8_t>((1U << 6) | ((frame % 8U) << 3)));
    put16(deti, 0xFFFF);
    tag("deti", deti);
    Bytes stream = {static_cast<std::uint8_t>((scid & 0x3FU) << 2), 0, 0};
    stream.insert(stream.end(), data.begin(), data.end());
    const char name[4] = {'e', 's', 't', 1};
    payload.insert(payload.end(), name, name + 4);
    put16(payload, (stream.size() * 8) >> 16);
    put16(payload, stream.size() * 8);
    payload.insert(payload.end(), stream.begin(), stream.end());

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
