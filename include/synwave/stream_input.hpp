// =============================================================================
// SYNWAVE - include/synwave/stream_input.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "synwave/rate_convert.hpp"
#include "synwave/audio_input.hpp"
#include "synwave/contribution.hpp"
#include "synwave/live_buffer.hpp"
#include "synwave/pipe_process.hpp"
#include "synwave/sdp.hpp"
#include "synwave/test_signal.hpp"
#include "synwave/text_config.hpp"

#ifndef _WIN32
#include <netdb.h>
#endif

namespace synwave::encoder::input {

// Where the audio of the service comes from: a looped file, raw PCM over TCP, RTP with L16 or L24 (RFC 3550, 3551, 3190),
// an AES67 stream described by an SDP file, a sound card (ALSA, through arecord), an Icecast style HTTP stream with its
// titles, a GStreamer pipeline, a VLC location, a JACK client (the three through the programs of those projects, which are
// not part of SYNWAVE) or a program of the user that writes raw PCM. Whatever it is, the service takes stereo floats at 48 kHz at its own
// pace; a source with its own clock is resampled to it (live_buffer.hpp). No audio decoder is included: compressed streams
// need a program of the user.

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kSampleRate = 48000;
constexpr std::size_t kFileMaxBytes = 256U * 1024U * 1024U;

enum class Kind { None, File, Tcp, Rtp, Http, Command, Alsa, Sdp, Gst, Vlc, Jack, Test };

struct Spec {
    Kind kind = Kind::None;
    std::string target;               // file name, command, or the path of the HTTP request
    std::string host;                 // HTTP only
    contribution::Endpoint endpoint;  // TCP and RTP: a numeric IPv4 address; HTTP: the port
};

// An ALSA device name such as default, hw:1,0 or plughw:CARD=Device: nothing that could say anything else to the shell.
inline bool usable_device(std::string_view name) {
    return !name.empty() && name.size() <= 64 && name.front() != '-' && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::string_view("_:,.=-").find(c) != std::string_view::npos;
    });
}

// "file:NAME", "tcp:a.b.c.d:port", "rtp:a.b.c.d:port", "sdp:NAME", "alsa:DEVICE", "http://host[:port]/path",
// "gst:PIPELINE or URI", "vlc:LOCATION", "jack:CLIENT" or "command:...". False leaves `out` as it was.
inline bool parse_spec(std::string_view value, Spec& out) {
    Spec s;
    const std::string_view original = value;
    const auto after = [&](std::string_view prefix) {
        if (value.size() <= prefix.size() || value.substr(0, prefix.size()) != prefix) {
            return false;
        }
        value.remove_prefix(prefix.size());
        return true;
    };
    if (after("test:")) {
        s.kind = Kind::Test;
        s.target = std::string(value);
        TestSignal check;
        if (!check.parse(value)) {
            return false;
        }
    } else if (after("file:")) {
        s.kind = Kind::File;
        s.target = std::string(value);
    } else if (after("sdp:")) {
        s.kind = Kind::Sdp;
        s.target = std::string(value);
    } else if (after("alsa:")) {
        s.kind = Kind::Alsa;
        s.target = std::string(value);
        if (!usable_device(value)) {
            return false;
        }
    } else if (after("gst:") || after("vlc:")) {
        // Every word of these reaches the program as one argument of its own, between single quotes (program_for).
        s.kind = original.substr(0, 4) == "gst:" ? Kind::Gst : Kind::Vlc;
        s.target = std::string(value);
        if (!text::printable(value) || value.size() > 1024 || value.find('\'') != std::string_view::npos ||
            value.front() == '-' || value.find_first_not_of(' ') == std::string_view::npos) {
            return false;
        }
    } else if (after("jack:")) {
        s.kind = Kind::Jack;
        s.target = std::string(value);
        if (!usable_device(value) || value.find(':') != std::string_view::npos) {
            return false;
        }
    } else if (after("command:")) {
        s.kind = Kind::Command;
        s.target = std::string(value);
        if (!text::printable(value) || value.size() > 1024) {
            return false;
        }
    } else if (after("tcp:")) {
        s.kind = Kind::Tcp;
        if (!contribution::parse_endpoint(value, s.endpoint)) {
            return false;
        }
    } else if (after("rtp:")) {
        s.kind = Kind::Rtp;
        if (!contribution::parse_endpoint(value, s.endpoint)) {
            return false;
        }
    } else if (after("http://")) {
        s.kind = Kind::Http;
        const std::size_t slash = value.find('/');
        std::string_view host = value.substr(0, slash);
        s.target = slash == std::string_view::npos ? "/" : std::string(value.substr(slash));
        s.endpoint.port = 80;
        const std::size_t colon = host.rfind(':');
        if (colon != std::string_view::npos) {
            unsigned long port = 0;
            if (!text::to_unsigned(host.substr(colon + 1), 10, 65535UL, port) || port == 0) {
                return false;
            }
            s.endpoint.port = port;
            host = host.substr(0, colon);
        }
        s.host = std::string(host);
        // Nothing that could add a line to the request.
        if (s.host.empty() || !text::printable(value) || value.find_first_of(" \r\n\t@") != std::string_view::npos) {
            return false;
        }
    } else {
        return false;
    }
    out = std::move(s);
    return true;
}

// The shell command of a gst:, vlc: or jack: input: it writes raw PCM in `format` (48 kHz) on its standard output. Empty for
// any other kind. GStreamer needs gst-launch-1.0, VLC needs cvlc; a JACK input is a GStreamer jackaudiosrc whose ports are
// left for the operator to connect.
inline std::string program_for(const Spec& spec, const AudioFormat& format) {
    const std::string channels = std::to_string(format.channels);
    const char* gst_format = format.format == SampleFormat::S16 ? "S16LE" : format.format == SampleFormat::S24 ? "S24LE" : "F32LE";
    const std::string tail = std::string(" ! audioconvert ! audioresample ! 'audio/x-raw,format=") + gst_format +
                             ",rate=48000,channels=" + channels + ",layout=interleaved' ! fdsink fd=1";
    if (spec.kind == Kind::Jack) {
        return "exec gst-launch-1.0 -q jackaudiosrc connect=none 'client-name=" + spec.target + "' ! 'audio/x-raw,channels=" +
               channels + "'" + tail;
    }
    if (spec.kind == Kind::Gst) {
        std::string words;
        if (spec.target.find("://") != std::string::npos && spec.target.find(' ') == std::string::npos) {
            words = " uridecodebin 'uri=" + spec.target + "'";
        } else {
            for (std::size_t from = spec.target.find_first_not_of(' '); from != std::string::npos;) {
                const std::size_t to = spec.target.find(' ', from);
                words += " '" + spec.target.substr(from, to == std::string::npos ? std::string::npos : to - from) + "'";
                from = spec.target.find_first_not_of(' ', to);
            }
        }
        // sync=true: the pipeline runs at the pace of its own clock, a file too.
        return "exec gst-launch-1.0 -q" + words + tail + " sync=true";
    }
    if (spec.kind == Kind::Vlc) {
        const char* codec = format.format == SampleFormat::S16 ? "s16l" : format.format == SampleFormat::S24 ? "s24l" : "fl32";
        return std::string("exec cvlc --intf dummy --quiet --no-video --sout '#transcode{acodec=") + codec +
               ",channels=" + channels + ",samplerate=48000}:std{access=file,mux=raw,dst=-}' '" + spec.target + "' vlc://quit";
    }
    return std::string();
}

// Takes the titles out of an Icecast style stream: after every `interval` bytes of audio comes one length byte (in units of
// 16 bytes) and that much text, such as StreamTitle='Artist - Title';. An interval of 0 means the stream has none.
class IcyParser {
public:
    void reset(std::size_t interval) {
        interval_ = interval;
        audio_left_ = interval;
        meta_left_ = 0;
        in_length_ = false;
        meta_.clear();
    }

    void push(const std::uint8_t* data, std::size_t size, Bytes& audio) {
        if (interval_ == 0) {
            audio.insert(audio.end(), data, data + size);
            return;
        }
        std::size_t at = 0;
        while (at < size) {
            if (audio_left_ > 0) {
                const std::size_t take = std::min(audio_left_, size - at);
                audio.insert(audio.end(), data + at, data + at + take);
                at += take;
                audio_left_ -= take;
                in_length_ = audio_left_ == 0;
            } else if (in_length_) {
                meta_left_ = static_cast<std::size_t>(data[at++]) * 16U;
                in_length_ = false;
                meta_.clear();
                if (meta_left_ == 0) {
                    audio_left_ = interval_;
                }
            } else {
                const std::size_t take = std::min(meta_left_, size - at);
                meta_.append(reinterpret_cast<const char*>(data + at), take);
                at += take;
                meta_left_ -= take;
                if (meta_left_ == 0) {
                    take_title();
                    audio_left_ = interval_;
                }
            }
        }
    }

    // The bytes of the last title received, as they came.
    const std::string& title() const { return title_; }
    void forget_title() { title_.clear(); }

private:
    void take_title() {
        constexpr std::string_view key = "StreamTitle='";
        const std::size_t from = meta_.find(key);
        if (from == std::string::npos) {
            return;
        }
        // A title may hold "';" itself: it ends where the next field starts, or at the last one of the block.
        std::size_t to = meta_.find("';Stream", from + key.size());
        if (to == std::string::npos) {
            to = meta_.rfind("';");
            to = to != std::string::npos && to >= from + key.size() ? to : std::string::npos;
        }
        if (to == std::string::npos) {
            to = meta_.find('\0', from + key.size());
        }
        title_ = meta_.substr(from + key.size(), to == std::string::npos ? std::string::npos : to - from - key.size());
    }

    std::size_t interval_ = 0;
    std::size_t audio_left_ = 0;
    std::size_t meta_left_ = 0;
    bool in_length_ = false;
    std::string meta_;
    std::string title_;
};

// Whether an IPv4 address (host byte order) is one of the internet: not this computer, a private, shared, link local,
// benchmarking, multicast or reserved one.
inline bool internet_ipv4(std::uint32_t a) {
    const auto in = [a](std::uint32_t network, unsigned bits) { return (a >> (32U - bits)) == (network >> (32U - bits)); };
    return !(in(0x00000000U, 8) || in(0x0A000000U, 8) || in(0x64400000U, 10) || in(0x7F000000U, 8) || in(0xA9FE0000U, 16) ||
             in(0xAC100000U, 12) || in(0xC0000000U, 24) || in(0xC0A80000U, 16) || in(0xC6120000U, 15) || (a >> 28) >= 0xEU);
}

// The HTTP side of an Icecast style stream, without TLS. It never blocks (the name of the configured address is resolved
// once, in open(); the name of a redirection is resolved on a thread of its own), tries again after a pause that doubles up
// to thirty seconds and drops a connection that is silent for ten. A redirection is not trusted: it is followed, at most
// five times in a row, to an address of the internet or to the very host that was configured, and never to another machine
// of this computer or of its network.
class HttpStream {
public:
    static constexpr std::size_t kHeaderMax = 16384;

    HttpStream() = default;
    HttpStream(const HttpStream&) = delete;
    HttpStream& operator=(const HttpStream&) = delete;
    ~HttpStream() { contribution::detail::shut(handle_); }

    bool open(const Spec& spec) {
        if (contribution::detail::tcp_socket_ready() == false) {
            return false;
        }
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* found = nullptr;
        if (getaddrinfo(spec.host.c_str(), nullptr, &hints, &found) != 0 || found == nullptr) {
            return false;
        }
        std::memcpy(&address_, found->ai_addr, sizeof address_);
        freeaddrinfo(found);
        address_.sin_port = htons(static_cast<std::uint16_t>(spec.endpoint.port));
        configured_ = spec;
        configured_address_ = address_;
        ask(spec);
        return true;
    }

    // Appends the audio bytes that have arrived, while `audio` holds less than `limit`.
    void poll(std::int64_t now_ms, Bytes& audio, std::size_t limit) {
        if (handle_ == contribution::kNone) {
            if (now_ms < retry_ms_ || !looked_up(now_ms)) {
                return;
            }
            connect_now(now_ms);
            return;
        }
        if (sent_ < request_.size()) {
            if (!contribution::detail::writable(handle_)) {
                if (now_ms - heard_ms_ > 10000) {
                    drop(now_ms);
                }
                return;
            }
#ifdef _WIN32
            const long n = ::send(handle_, request_.data() + sent_, static_cast<int>(request_.size() - sent_), 0);
#else
            const long n = static_cast<long>(::send(handle_, request_.data() + sent_, request_.size() - sent_, MSG_NOSIGNAL));
#endif
            if (n < 0) {
                if (!contribution::detail::would_block()) {
                    drop(now_ms);
                }
                return;
            }
            sent_ += static_cast<std::size_t>(n);
            return;
        }
        std::uint8_t buffer[4096];
        while (audio.size() < limit) {
            const long got = static_cast<long>(recv(handle_, reinterpret_cast<char*>(buffer), sizeof buffer, 0));
            if (got <= 0) {
                if (got == 0 || !contribution::detail::would_block() || now_ms - heard_ms_ > 10000) {
                    drop(now_ms);
                }
                return;
            }
            heard_ms_ = now_ms;
            if (!take(buffer, static_cast<std::size_t>(got), audio)) {
                if (redirect_ != Redirect::None) {
                    contribution::detail::shut(handle_);
                    retry_ms_ = now_ms;  // the next address at once
                    redirect_ = Redirect::None;
                } else {
                    drop(now_ms);
                }
                return;
            }
        }
    }

    // True while a 200 response is being received.
    bool connected() const { return in_body_; }
    const std::string& title() const { return icy_.title(); }
    std::size_t failures() const { return failures_; }

private:
    enum class Redirect { None, Follow };

    // The answer of the thread that resolves the name of a redirection.
    struct Lookup {
        std::atomic<bool> done{false};
        bool found = false;
        sockaddr_in address{};
    };

    void ask(const Spec& spec) {
        request_ = "GET " + spec.target + " HTTP/1.0\r\nHost: " + spec.host + ":" + std::to_string(spec.endpoint.port) +
                   "\r\nUser-Agent: SYNWAVE-ENCODER\r\nIcy-MetaData: 1\r\nConnection: close\r\n\r\n";
    }

    // Starts to follow the Location of a redirection. False when it is not one that is followed.
    bool follow(std::string_view location) {
        Spec next;
        if (location.substr(0, 1) == "/" && location.substr(0, 2) != "//") {
            if (!text::printable(location) || location.find_first_of(" \r\n\t") != std::string_view::npos) {
                return false;
            }
            next = current_.kind == Kind::Http ? current_ : configured_;
            next.target = std::string(location);
        } else if (!parse_spec(location, next) || next.kind != Kind::Http) {
            return false;  // https, a file or anything else
        }
        if (++hops_ > 5) {
            return false;
        }
        current_ = next;
        ask(next);
        auto lookup = std::make_shared<Lookup>();
        const std::string host = next.host;
        const auto port = static_cast<std::uint16_t>(next.endpoint.port);
        try {
            std::thread([lookup, host, port] {
                addrinfo hints{};
                hints.ai_family = AF_INET;
                hints.ai_socktype = SOCK_STREAM;
                addrinfo* found = nullptr;
                if (getaddrinfo(host.c_str(), nullptr, &hints, &found) == 0 && found != nullptr) {
                    std::memcpy(&lookup->address, found->ai_addr, sizeof lookup->address);
                    lookup->address.sin_port = htons(port);
                    lookup->found = true;
                    freeaddrinfo(found);
                }
                lookup->done = true;
            }).detach();
        } catch (const std::system_error&) {
            return false;
        }
        lookup_ = std::move(lookup);
        return true;
    }

    // True when there is an address to connect to; a redirection that is refused goes back to the configured one.
    bool looked_up(std::int64_t now_ms) {
        if (!lookup_) {
            return true;
        }
        if (!lookup_->done) {
            return false;
        }
        const sockaddr_in found = lookup_->address;
        const bool usable = lookup_->found && (found.sin_addr.s_addr == configured_address_.sin_addr.s_addr ||
                                               internet_ipv4(ntohl(found.sin_addr.s_addr)));
        lookup_.reset();
        if (!usable) {
            drop(now_ms);
            return false;
        }
        address_ = found;
        return true;
    }

    void connect_now(std::int64_t now_ms) {
        retry_ms_ = now_ms + pause_ms_;
        pause_ms_ = std::min<std::int64_t>(pause_ms_ * 2, 30000);
        handle_ = contribution::detail::tcp_socket();
        if (handle_ == contribution::kNone) {
            return;
        }
        heard_ms_ = now_ms;
        sent_ = 0;
        header_.clear();
        in_body_ = false;
        if (connect(handle_, reinterpret_cast<const sockaddr*>(&address_), sizeof(address_)) != 0) {
#ifdef _WIN32
            const bool pending = WSAGetLastError() == WSAEWOULDBLOCK;
#else
            const bool pending = errno == EINPROGRESS;
#endif
            if (!pending) {
                drop(now_ms);
            }
        }
    }

    bool take(const std::uint8_t* data, std::size_t size, Bytes& audio) {
        if (in_body_) {
            icy_.push(data, size, audio);
            return true;
        }
        header_.append(reinterpret_cast<const char*>(data), size);
        const std::size_t end = header_.find("\r\n\r\n");
        if (end == std::string::npos) {
            return header_.size() <= kHeaderMax;
        }
        const std::size_t first = header_.find("\r\n");
        const std::string status = header_.substr(0, first);
        const std::size_t space = status.find(' ');
        if (space == std::string::npos) {
            return false;
        }
        unsigned long interval = 0;
        std::string lower = header_.substr(0, end + 2);
        for (char& c : lower) {
            c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
        const std::string code = status.substr(space + 1, 3);
        if (code == "301" || code == "302" || code == "303" || code == "307" || code == "308") {
            const std::size_t where = lower.find("\r\nlocation:");
            if (where != std::string::npos) {
                const std::size_t from = where + 11;
                const std::string_view location =
                    text::trim(std::string_view(header_).substr(from, lower.find("\r\n", from) - from));
                redirect_ = follow(location) ? Redirect::Follow : Redirect::None;
            }
            return false;
        }
        if (code != "200") {
            return false;
        }
        const std::size_t at = lower.find("\r\nicy-metaint:");
        if (at != std::string::npos) {
            const std::size_t from = at + 14;
            const std::string_view number = text::trim(std::string_view(lower).substr(from, lower.find("\r\n", from) - from));
            if (!text::to_unsigned(number, 10, 1UL << 20, interval)) {
                return false;
            }
        }
        icy_.reset(interval);
        in_body_ = true;
        pause_ms_ = 500;
        hops_ = 0;
        const std::string body = header_.substr(end + 4);
        header_.clear();
        icy_.push(reinterpret_cast<const std::uint8_t*>(body.data()), body.size(), audio);
        return true;
    }

    void drop(std::int64_t now_ms) {
        contribution::detail::shut(handle_);
        in_body_ = false;
        retry_ms_ = std::max(retry_ms_, now_ms + 500);
        ++failures_;
        // The next try starts again from what was configured.
        if (hops_ != 0) {
            hops_ = 0;
            current_ = Spec{};
            address_ = configured_address_;
            ask(configured_);
        }
    }

    contribution::Handle handle_ = contribution::kNone;
    sockaddr_in address_{};
    sockaddr_in configured_address_{};
    Spec configured_;
    Spec current_;  // the address a redirection led to
    std::shared_ptr<Lookup> lookup_;
    Redirect redirect_ = Redirect::None;
    unsigned hops_ = 0;
    std::string request_;
    std::string header_;
    std::size_t sent_ = 0;
    std::int64_t retry_ms_ = 0;
    std::int64_t pause_ms_ = 500;
    std::int64_t heard_ms_ = 0;
    bool in_body_ = false;
    std::size_t failures_ = 0;
    IcyParser icy_;
};

// RTP packets put back in order. A packet that is missing is given up once `kWindow` later ones wait; late and repeated
// packets are dropped. Nothing is made up in place of what was lost.
class RtpReorder {
public:
    static constexpr std::size_t kWindow = 8;

    // Takes one datagram and appends the payload that is now in order. False when it is not a usable RTP packet.
    bool push(const std::uint8_t* data, std::size_t size, Bytes& out) {
        if (size < 12 || (data[0] >> 6) != 2) {
            return false;
        }
        std::size_t begin = 12 + static_cast<std::size_t>(data[0] & 0x0F) * 4;
        if ((data[0] & 0x10) != 0) {  // header extension
            if (size < begin + 4) {
                return false;
            }
            begin += 4 + ((static_cast<std::size_t>(data[begin + 2]) << 8) | data[begin + 3]) * 4;
        }
        std::size_t end = size;
        if ((data[0] & 0x20) != 0) {  // padding: its length is the last byte
            if (data[size - 1] == 0 || data[size - 1] > size) {
                return false;
            }
            end = size - data[size - 1];
        }
        if (begin >= end) {
            return false;
        }
        const auto sequence = static_cast<std::uint16_t>((data[2] << 8) | data[3]);
        const std::uint32_t source = (static_cast<std::uint32_t>(data[8]) << 24) | (static_cast<std::uint32_t>(data[9]) << 16) |
                                     (static_cast<std::uint32_t>(data[10]) << 8) | data[11];
        if (!started_ || source != source_) {  // a new sender starts its own numbering
            waiting_.clear();
            started_ = true;
            source_ = source;
            next_ = sequence;
        }
        const auto ahead = static_cast<std::uint16_t>(sequence - static_cast<std::uint16_t>(next_));
        if (ahead >= 0x8000U) {
            ++late_;
            return true;
        }
        if (!waiting_.emplace(next_ + ahead, Bytes(data + begin, data + end)).second) {
            ++late_;
            return true;
        }
        while (!waiting_.empty()) {
            const auto first = waiting_.begin();
            if (first->first != next_) {
                if (waiting_.size() <= kWindow) {
                    break;
                }
                lost_ += static_cast<std::size_t>(first->first - next_);
                next_ = first->first;
            }
            out.insert(out.end(), first->second.begin(), first->second.end());
            waiting_.erase(first);
            ++next_;
        }
        return true;
    }

    std::size_t lost() const { return lost_; }
    std::size_t late() const { return late_; }

private:
    std::map<std::uint64_t, Bytes> waiting_;
    std::uint64_t next_ = 0;
    std::uint32_t source_ = 0;
    std::size_t lost_ = 0;
    std::size_t late_ = 0;
    bool started_ = false;
};

// The header of a WAV file: PCM of 16 or 24 bits or 32-bit float, mono or stereo (`most` 8: up to eight channels), at 48 kHz
// (`any_rate`: at any rate that convert_rate takes).
// `begin` and `size` give the samples. An empty string on success.
inline std::string parse_wav(const Bytes& file, AudioFormat& format, std::size_t& begin, std::size_t& size,
                             unsigned most = 2, bool any_rate = false) {
    const auto u16 = [&](std::size_t at) { return static_cast<unsigned>(file[at]) | (static_cast<unsigned>(file[at + 1]) << 8); };
    const auto u32 = [&](std::size_t at) { return static_cast<std::uint32_t>(u16(at)) | (static_cast<std::uint32_t>(u16(at + 2)) << 16); };
    if (file.size() < 12 || std::memcmp(file.data(), "RIFF", 4) != 0 || std::memcmp(file.data() + 8, "WAVE", 4) != 0) {
        return "not a WAV file";
    }
    bool have_format = false;
    AudioFormat found;
    for (std::size_t at = 12; at + 8 <= file.size();) {
        const std::size_t length = u32(at + 4);
        const std::size_t body = at + 8;
        if (std::memcmp(file.data() + at, "fmt ", 4) == 0 && length >= 16 && length <= file.size() - body) {
            unsigned code = u16(body);
            if (code == 0xFFFE && length >= 40) {
                code = u16(body + 24);  // WAVE_FORMAT_EXTENSIBLE: the code starts the sub format
            }
            const unsigned bits = u16(body + 14);
            found.channels = u16(body + 2);
            found.sample_rate_hz = u32(body + 4);
            if (code == 1 && bits == 16) {
                found.format = SampleFormat::S16;
            } else if (code == 1 && bits == 24) {
                found.format = SampleFormat::S24;
            } else if (code == 3 && bits == 32) {
                found.format = SampleFormat::F32;
            } else {
                return "the WAV file must be PCM of 16 or 24 bits or 32-bit float";
            }
            have_format = true;
        } else if (std::memcmp(file.data() + at, "data", 4) == 0) {
            if (!have_format) {
                return "the WAV file has no format before its data";
            }
            const bool rate_taken = any_rate ? convertible_rate(found.sample_rate_hz) : found.sample_rate_hz == kSampleRate;
            if (found.channels < 1 || found.channels > most || !rate_taken) {
                const std::string channels = most > 2 ? "1 to 8 channels" : "mono or stereo";
                return "the WAV file must be " + (most > 2 ? "of " + channels : channels) +
                       (any_rate ? " at 8000 to 192000 Hz" : " at 48000 Hz");
            }
            format = found;
            begin = body;
            size = std::min(length, file.size() - body);
            size -= size % frame_bytes(found);
            return size == 0 ? "the WAV file has no audio" : std::string();
        }
        if (length > file.size() - body) {
            break;
        }
        at = body + length + (length & 1U);
    }
    return "the WAV file has no audio";
}

// Drift compensation: Auto is on for sources that run on a clock of their own and cannot be held back (ALSA, RTP, AES67,
// HTTP, JACK, GStreamer and VLC reading from a network address), off for files, TCP and programs.
enum class Drift { Auto, On, Off };

struct Settings {
    Spec spec;
    AudioFormat format{};  // of raw PCM; a WAV file or an SDP description says its own
    std::string decoder;   // HTTP only: a program that reads the stream and writes raw PCM in `format`
    Drift drift = Drift::Auto;
    unsigned buffer_ms = 0;  // target of the drift buffer and of the prefill; 0 = the value of the kind of input
    // Inputs without a drift buffer: audio is held until buffer_ms (200) of it wait, at the start and after running dry, so
    // that a sender or a program that comes late on a loaded computer leaves no gap. Auto is on for command and vlc inputs.
    Drift prefill = Drift::Auto;
    int gain_db = 0;
    std::string interface;  // RTP and AES67 multicast: the address of the network port; empty lets the system choose
    unsigned pair = 1;      // AES67 with more than two channels: the first channel of the stereo pair taken
    bool downmix = false;   // inputs of 3 to 8 channels mixed down to two (downmix_to_stereo), instead of a pair
    bool resample = false;  // file inputs at other rates than 48 kHz converted to it
    unsigned rate = 48000;  // of a raw PCM file (a WAV file says its own)
    // A second source that takes over while the first one gives nothing or only silence; none unless one is named.
    Spec backup{};
    unsigned backup_after_s = 10;  // how long the first has to be silent or missing
    unsigned backup_return_s = 5;  // how long it has to have sound again before it is taken back
    int backup_threshold_db = -60;  // under this a sample counts as silence
};

// One audio input. Every call of read() gives the next `frames` sample frames as interleaved stereo at 48 kHz.
class Source {
public:
    Source() = default;
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    ~Source() { close_socket(); }

    // `directory` is where relative paths start and where programs run. With `dry_run` files are read and nothing else is
    // opened. An empty string on success.
    std::string open(const Settings& settings, const std::string& directory, bool dry_run) {
        settings_ = settings;
        directory_ = directory;
        format_ = settings.format;
        format_.sample_rate_hz = kSampleRate;
        if (frame_bytes(format_) == 0 || format_.channels > (settings.downmix ? kMostChannels : 2U)) {
            return "the input must be mono or stereo, or have the down-mix on (up to eight channels)";
        }
        const Spec& spec = settings_.spec;
        if (settings.backup.kind != Kind::None) {
            Settings second = settings;
            second.spec = settings.backup;
            second.backup = Spec{};
            spare_ = std::make_unique<Source>();
            const std::string problem = spare_->open(second, directory, dry_run);
            if (!problem.empty()) {
                return "backup: " + problem;
            }
        }
        if (spec.kind == Kind::Test) {
            return test_.parse(spec.target) ? std::string() : "there is no such test signal";
        }
        if (spec.kind == Kind::Http && settings_.decoder.empty()) {
            return "an http input needs a decoder program";
        }
        if (spec.kind == Kind::File) {
            return open_file();
        }
        wire_channels_ = format_.channels;
        if (spec.kind == Kind::Sdp) {
            const std::string problem = open_description();
            if (!problem.empty()) {
                return problem;
            }
        }
        const bool network_vlc =
            spec.kind == Kind::Vlc && spec.target.find("://") != std::string::npos && spec.target.rfind("file://", 0) != 0;
        const bool own_clock = spec.kind == Kind::Alsa || spec.kind == Kind::Rtp || spec.kind == Kind::Sdp || spec.kind == Kind::Http ||
                               spec.kind == Kind::Jack || spec.kind == Kind::Gst || network_vlc;
        if (settings_.drift == Drift::On || (settings_.drift == Drift::Auto && own_clock)) {
            const unsigned kind_target = spec.kind == Kind::Http || spec.kind == Kind::Vlc ? 500U : spec.kind == Kind::Gst ? 200U : 100U;
            live_ = std::make_unique<LiveBuffer>(settings_.buffer_ms != 0 ? settings_.buffer_ms : kind_target);
        } else if (settings_.prefill == Drift::On ||
                   (settings_.prefill == Drift::Auto && (spec.kind == Kind::Command || spec.kind == Kind::Vlc))) {
            const std::size_t ms = settings_.buffer_ms != 0 ? settings_.buffer_ms : 200U;
            prefill_bytes_ = ms * (kSampleRate / 1000U) * frame_bytes(format_);
            filling_ = true;
        }
        if ((spec.kind == Kind::Rtp || spec.kind == Kind::Sdp) && format_.format == SampleFormat::F32) {
            return "RTP carries L16 (s16) or L24 (s24)";
        }
        if (dry_run) {
            return std::string();
        }
        switch (spec.kind) {
            case Kind::Tcp:
                listener_ = std::make_unique<contribution::TcpListener>();
                return listener_->open(spec.endpoint) ? std::string() : "cannot listen on the address of the input";
            case Kind::Rtp:
            case Kind::Sdp:
                return open_udp() ? std::string() : "cannot listen for RTP on the address of the input";
            case Kind::Alsa: {
                const char* sample = format_.format == SampleFormat::S16 ? "S16_LE"
                                     : format_.format == SampleFormat::S24 ? "S24_3LE" : "FLOAT_LE";
                command_ = "exec arecord -q -D '" + spec.target + "' -t raw -f " + sample + " -r 48000 -c " +
                           std::to_string(format_.channels) + " --period-time=10000 --buffer-time=500000";
                return program_.start(command_, directory_);
            }
            case Kind::Http:
                http_ = std::make_unique<HttpStream>();
                if (!http_->open(spec)) {
                    return "the name of the stream server cannot be resolved";
                }
                return program_.start(settings_.decoder, directory_);
            case Kind::Command:
                command_ = spec.target;
                return program_.start(command_, directory_);
            case Kind::Gst:
            case Kind::Vlc:
            case Kind::Jack:
                command_ = program_for(settings_.spec, format_);
                return program_.start(command_, directory_);
            default:
                return "there is no input";
        }
    }

    // False when audio was missing: `stereo` is then silence, and what had arrived waits for the next call. With a backup
    // that has taken over, what comes is that of the backup.
    bool read(std::int64_t now_ms, std::size_t frames, std::vector<float>& stereo) {
        const bool arrived = read_own(now_ms, frames, stereo);
        if (!spare_) {
            return arrived;
        }
        const double threshold = std::pow(10.0, settings_.backup_threshold_db / 20.0);
        const bool sound = arrived && std::any_of(stereo.begin(), stereo.end(), [threshold](float v) {
                               return std::fabs(static_cast<double>(v)) >= threshold;
                           });
        const std::uint64_t passed = frames;
        quiet_frames_ = sound ? 0 : quiet_frames_ + passed;
        sound_frames_ = sound ? sound_frames_ + passed : 0;
        if (!on_backup_ && quiet_frames_ >= std::uint64_t{settings_.backup_after_s} * kSampleRate) {
            on_backup_ = true;
            ++switches_;
        } else if (on_backup_ && sound && sound_frames_ >= std::uint64_t{settings_.backup_return_s} * kSampleRate) {
            on_backup_ = false;
        }
        // A file waits to be needed and then starts at its beginning; anything live is read all the time, so that it is
        // not behind when it takes over.
        const bool waits = spare_->settings_.spec.kind == Kind::File || spare_->settings_.spec.kind == Kind::Test;
        if (!on_backup_) {
            if (waits) {
                spare_->at_ = 0;
                return arrived;
            }
            std::vector<float> unused;
            spare_->read(now_ms, frames, unused);
            return arrived;
        }
        return spare_->read(now_ms, frames, stereo);
    }

    // Null without a backup.
    const Source* backup() const { return spare_.get(); }
    bool on_backup() const { return on_backup_; }
    std::size_t backup_switches() const { return switches_; }

private:
    bool read_own(std::int64_t now_ms, std::size_t frames, std::vector<float>& stereo) {
        if (settings_.spec.kind == Kind::Test) {
            test_.read(frames, stereo);
            apply_gain(stereo);
            return true;
        }
        const std::size_t need = frames * frame_bytes(format_);
        Bytes data;
        if (settings_.spec.kind == Kind::File) {
            while (!file_.empty() && data.size() < need) {
                const std::size_t take = std::min(need - data.size(), file_.size() - at_);
                const auto from = file_.begin() + static_cast<std::ptrdiff_t>(at_);
                data.insert(data.end(), from, from + static_cast<std::ptrdiff_t>(take));
                at_ = (at_ + take) % file_.size();
            }
        } else {
            receive(now_ms, need);
            if (live_) {
                return read_live(frames, stereo);
            }
            // A program that has ended gives what it left, however little.
            if (filling_ && (buffer_.size() >= std::max(prefill_bytes_, need) || (!command_.empty() && !program_.running()))) {
                filling_ = false;
            }
            if (!filling_ && buffer_.size() < need && prefill_bytes_ != 0 && started_) {
                filling_ = true;
                ++underruns_;
            }
            if (!filling_ && buffer_.size() >= need) {
                started_ = true;
                data.assign(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(need));
                buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(need));
            }
        }
        std::vector<float> samples;
        if (data.size() != need || !decode_audio(format_, data.data(), data.size(), samples)) {
            stereo.assign(frames * 2, 0.0F);
            ++starved_;
            return false;
        }
        to_stereo(samples, stereo);
        apply_gain(stereo);
        return true;
    }

public:
    // The drift buffer, when this input has one.
    const LiveBuffer* live() const { return live_.get(); }
    Kind kind() const { return settings_.spec.kind; }

    // The title an HTTP stream sends, as it came; empty without one or while there is no connection.
    std::string title() const { return http_ && http_->connected() ? http_->title() : std::string(); }
    std::size_t starved() const { return starved_; }
    // Times a prefilled input ran dry after it had started.
    std::size_t underruns() const { return underruns_; }
    bool prefilled() const { return prefill_bytes_ != 0; }
    std::size_t lost_packets() const { return rtp_.lost(); }
    std::size_t dropped_bytes() const { return dropped_; }
    std::size_t restarts() const { return restarts_ + (http_ ? http_->failures() : 0); }
    const char* kind_name() const {
        constexpr const char* names[] = {"none", "file", "tcp", "rtp", "http", "command", "alsa", "aes67", "gstreamer", "vlc", "jack", "test"};
        return names[static_cast<int>(settings_.spec.kind)];
    }

private:
    void to_stereo(std::vector<float>& samples, std::vector<float>& stereo) const {
        if (format_.channels == 2) {
            stereo = std::move(samples);
            return;
        }
        if (format_.channels > 2) {
            stereo = downmix_to_stereo(samples, format_.channels);
            return;
        }
        stereo.clear();
        stereo.reserve(samples.size() * 2);
        for (const float v : samples) {
            stereo.push_back(v);
            stereo.push_back(v);
        }
    }

    void apply_gain(std::vector<float>& stereo) const {
        if (settings_.gain_db == 0) {
            return;
        }
        const float gain = std::pow(10.0F, static_cast<float>(settings_.gain_db) / 20.0F);
        for (float& v : stereo) {
            v = std::clamp(v * gain, -1.0F, 1.0F);
        }
    }

    // Everything that has arrived goes into the drift buffer; the service takes its frames from there.
    bool read_live(std::size_t frames, std::vector<float>& stereo) {
        const std::size_t whole = buffer_.size() - buffer_.size() % frame_bytes(format_);
        std::vector<float> samples;
        if (whole != 0 && decode_audio(format_, buffer_.data(), whole, samples)) {
            std::vector<float> both;
            to_stereo(samples, both);
            live_->push(both.data(), both.size() / 2);
        }
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(whole));
        if (!live_->read(frames, stereo)) {
            ++starved_;
            return false;
        }
        apply_gain(stereo);
        return true;
    }

    std::string open_description() {
        const std::filesystem::path path = std::filesystem::path(directory_) / std::filesystem::path(settings_.spec.target);
        std::ifstream in(path, std::ios::binary);
        std::string description(16384, '\0');
        in.read(description.data(), static_cast<std::streamsize>(description.size()));
        description.resize(static_cast<std::size_t>(in.gcount()));
        if (description.empty()) {
            return "cannot read " + settings_.spec.target;
        }
        SdpStream stream;
        const std::string problem = parse_sdp(description, stream);
        if (!problem.empty()) {
            return settings_.spec.target + ": " + problem;
        }
        settings_.spec.endpoint = contribution::Endpoint{stream.address, stream.port};
        sockaddr_in ignored{};
        if (!contribution::to_address(settings_.spec.endpoint, ignored)) {
            return settings_.spec.target + ": the address is not a numeric IPv4 address";
        }
        if (!settings_.downmix && stream.channels > 1 && (settings_.pair < 1 || settings_.pair >= stream.channels)) {
            return "the stream has no such pair of channels";
        }
        payload_type_ = static_cast<int>(stream.payload_type);
        format_.format = stream.bits == 16 ? SampleFormat::S16 : SampleFormat::S24;
        wire_channels_ = stream.channels;
        format_.channels = stream.channels == 1 ? 1 : settings_.downmix ? stream.channels : 2;
        return std::string();
    }

    std::string open_file() {
        const std::filesystem::path path = std::filesystem::path(directory_) / std::filesystem::path(settings_.spec.target);
        const std::string name = settings_.spec.target;
        std::error_code error;
        const std::uintmax_t length = std::filesystem::file_size(path, error);
        if (error) {
            return "cannot read " + name;
        }
        if (length > kFileMaxBytes) {
            return name + " is larger than 256 MB";
        }
        std::ifstream in(path, std::ios::binary);
        file_.resize(static_cast<std::size_t>(length));
        if (!in.read(reinterpret_cast<char*>(file_.data()), static_cast<std::streamsize>(length))) {
            return "cannot read " + name;
        }
        const std::string extension = path.extension().string();
        if (extension == ".wav" || extension == ".WAV") {
            std::size_t begin = 0;
            std::size_t size = 0;
            const std::string problem =
                parse_wav(file_, format_, begin, size, settings_.downmix ? kMostChannels : 2U, settings_.resample);
            if (!problem.empty()) {
                return name + ": " + problem;
            }
            file_.erase(file_.begin(), file_.begin() + static_cast<std::ptrdiff_t>(begin));
            file_.resize(size);
        } else if (settings_.resample) {
            format_.sample_rate_hz = settings_.rate;
        }
        file_.resize(file_.size() - file_.size() % frame_bytes(format_));
        if (!file_.empty() && format_.sample_rate_hz != kSampleRate) {
            return convert_file(name);
        }
        return file_.empty() ? "cannot read " + name : std::string();
    }

    // The whole file converted to 48 kHz once, kept as 32-bit floats.
    std::string convert_file(const std::string& name) {
        std::vector<float> samples;
        if (!decode_audio(format_, file_.data(), file_.size(), samples)) {
            return name + ": the file has samples that are not numbers";
        }
        const unsigned long long frames = samples.size() / format_.channels;
        if (frames * kSampleRate / format_.sample_rate_hz * format_.channels * sizeof(float) > kFileMaxBytes) {
            return name + " is larger than 256 MB at 48000 Hz";
        }
        samples = convert_rate(samples, format_.channels, format_.sample_rate_hz);
        format_.format = SampleFormat::F32;
        format_.sample_rate_hz = kSampleRate;
        file_.clear();
        file_.reserve(samples.size() * sizeof(float));
        for (const float v : samples) {
            std::uint32_t raw = 0;
            std::memcpy(&raw, &v, sizeof raw);
            for (int shift = 0; shift < 32; shift += 8) {
                file_.push_back(static_cast<std::uint8_t>(raw >> shift));
            }
        }
        return file_.empty() ? name + " is too short" : std::string();
    }

    bool open_udp() {
        sockaddr_in address{};
        ip_mreq group{};
        group.imr_interface.s_addr = htonl(INADDR_ANY);
        if (!settings_.interface.empty() && inet_pton(AF_INET, settings_.interface.c_str(), &group.imr_interface) != 1) {
            return false;
        }
        if (!contribution::detail::tcp_socket_ready() || !contribution::to_address(settings_.spec.endpoint, address)) {
            return false;
        }
        udp_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (udp_ == contribution::kNone) {
            return false;
        }
        contribution::detail::non_blocking(udp_);
        const int on = 1;
        setsockopt(udp_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
        const int room = 1 << 20;  // a stream of 1 ms packets must survive a late tick
        setsockopt(udp_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof(room));
        const std::uint32_t host = ntohl(address.sin_addr.s_addr);
        const bool multicast = (host >> 28) == 0xEU;
        sockaddr_in local = address;
#ifdef _WIN32
        if (multicast) {
            local.sin_addr.s_addr = htonl(INADDR_ANY);
        }
#endif
        if (bind(udp_, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
            close_socket();
            return false;
        }
        if (multicast) {
            group.imr_multiaddr = address.sin_addr;
            if (setsockopt(udp_, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&group), sizeof(group)) != 0) {
                close_socket();
                return false;
            }
        }
        return true;
    }

    void close_socket() { contribution::detail::shut(udp_); }

    // At most half a second waits. A sender that can be held back is held back; RTP cannot, so its oldest audio is dropped.
    void receive(std::int64_t now_ms, std::size_t need) {
        // With a drift buffer everything is taken as it comes; the buffer sees to its own level.
        const std::size_t limit = live_ ? std::max<std::size_t>(need * 80, buffer_.size() + need * 4)
                                  : std::max<std::size_t>(need * 20, prefill_bytes_ + need * 4);
        switch (settings_.spec.kind) {
            case Kind::Tcp:
                if (listener_) {
                    listener_->poll(buffer_, limit);
                }
                break;
            case Kind::Rtp:
            case Kind::Sdp:
                receive_rtp(limit);
                break;
            case Kind::Alsa:
            case Kind::Command:
            case Kind::Gst:
            case Kind::Vlc:
            case Kind::Jack:
                restart(command_, now_ms);
                program_.read(buffer_, limit);
                break;
            case Kind::Http:
                if (http_) {
                    restart(settings_.decoder, now_ms);
                    http_->poll(now_ms, compressed_, 65536);
                    const std::size_t taken = program_.write(compressed_.data(), compressed_.size());
                    compressed_.erase(compressed_.begin(), compressed_.begin() + static_cast<std::ptrdiff_t>(taken));
                    program_.read(buffer_, limit);
                }
                break;
            default:
                break;
        }
    }

    // A program that has ended is started again after two seconds.
    void restart(const std::string& command, std::int64_t now_ms) {
        if (program_.running()) {
            return;
        }
        if (restart_ms_ < 0) {
            restart_ms_ = now_ms + 2000;
        } else if (now_ms >= restart_ms_) {
            restart_ms_ = -1;
            ++restarts_;
            program_.start(command, directory_);
        }
    }

    void receive_rtp(std::size_t limit) {
        std::uint8_t packet[9000];
        for (int i = 0; i < 1000 && udp_ != contribution::kNone; ++i) {
            const long got = static_cast<long>(recv(udp_, reinterpret_cast<char*>(packet), sizeof packet, 0));
            if (got <= 0) {
                break;
            }
            if (payload_type_ >= 0 && (got < 2 || (packet[1] & 0x7F) != payload_type_)) {
                continue;  // another stream sent to the same group
            }
            Bytes ordered;
            rtp_.push(packet, static_cast<std::size_t>(got), ordered);
            if (wire_channels_ > 2 && !settings_.downmix) {
                take_pair(ordered);
            }
            const std::size_t width = bytes_per_sample(format_.format);
            if (format_.format != SampleFormat::F32) {  // L16 and L24 travel with the most significant byte first
                for (std::size_t at = 0; at + width <= ordered.size(); at += width) {
                    std::swap(ordered[at], ordered[at + width - 1]);
                }
            }
            ordered.resize(ordered.size() - ordered.size() % frame_bytes(format_));
            buffer_.insert(buffer_.end(), ordered.begin(), ordered.end());
        }
        if (buffer_.size() > limit) {
            std::size_t excess = buffer_.size() - limit;
            excess -= excess % frame_bytes(format_);
            buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(excess));
            dropped_ += excess;
        }
    }

    // Keeps the two channels of the pair from a payload with more.
    void take_pair(Bytes& payload) const {
        const std::size_t width = bytes_per_sample(format_.format);
        const std::size_t step = width * wire_channels_;
        std::size_t out = 0;
        for (std::size_t at = 0; at + step <= payload.size(); at += step) {
            const std::size_t from = at + (settings_.pair - 1) * width;
            std::memmove(payload.data() + out, payload.data() + from, 2 * width);
            out += 2 * width;
        }
        payload.resize(out);
    }

    std::unique_ptr<Source> spare_;
    TestSignal test_;
    std::uint64_t quiet_frames_ = 0;
    std::uint64_t sound_frames_ = 0;
    std::size_t switches_ = 0;
    bool on_backup_ = false;
    Settings settings_;
    std::string directory_;
    std::string command_;
    std::unique_ptr<LiveBuffer> live_;
    unsigned wire_channels_ = 2;
    int payload_type_ = -1;
    AudioFormat format_{};
    Bytes file_;
    std::size_t at_ = 0;
    Bytes buffer_;      // raw PCM that waits
    Bytes compressed_;  // HTTP stream that the decoder has not taken yet
    std::unique_ptr<contribution::TcpListener> listener_;
    std::unique_ptr<HttpStream> http_;
    io::PipeProcess program_;
    std::int64_t restart_ms_ = -1;
    RtpReorder rtp_;
    contribution::Handle udp_ = contribution::kNone;
    std::size_t starved_ = 0;
    std::size_t underruns_ = 0;
    std::size_t prefill_bytes_ = 0;
    bool filling_ = false;
    bool started_ = false;
    std::size_t dropped_ = 0;
    std::size_t restarts_ = 0;
};

}  // namespace synwave::encoder::input
