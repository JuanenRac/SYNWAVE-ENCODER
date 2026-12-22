// =============================================================================
// SYNWAVE - include/synwave/external_encoder.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "synwave/dabplus_superframe.hpp"
#include "synwave/text_config.hpp"

namespace synwave::encoder::external {

// The input from an external DAB+ encoder: a program of the user, run as a process of its own, that writes DAB+ audio super
// frames (ETSI TS 102 563, with their Reed-Solomon bytes) one after the other to its standard output. SYNWAVE neither
// includes nor links that program, and distributes none. No real encoder has been tried with this input.

struct Settings {
    bool enabled = false;        // nothing is run unless this is on
    std::string command;         // handed to the command shell as it is: only the operator of the machine writes it
    unsigned bitrate_kbps = 64;  // of the sub-channel; the program must be set to the same
};

// Reads "key = value" lines over the defaults (docs/examples/external_encoder.conf). On success the result is stored in
// `settings` and the returned string is empty; otherwise `settings` is left unchanged.
inline std::string parse_settings(std::string_view source, Settings& settings) {
    Settings s;
    for (const text::Line& line : text::lines_of(source)) {
        const std::string where = "line " + std::to_string(line.number) + ": ";
        std::string key;
        std::string_view value;
        if (!text::split_pair(line.content, key, value)) {
            return where + "expected key = value";
        }
        bool ok = true;
        unsigned long whole = 0;
        if (key == "enabled") {
            ok = text::to_bool(value, s.enabled);
        } else if (key == "command") {
            ok = value.size() <= 1024 && text::printable(value);
            s.command = std::string(value);
        } else if (key == "bitrate_kbps") {
            ok = text::to_unsigned(value, 10, 100000UL, whole);
            s.bitrate_kbps = static_cast<unsigned>(whole);
        } else {
            return where + "unknown key " + key;
        }
        if (!ok) {
            return where + "bad value for " + key;
        }
    }
    if (dabplus::subchannel_index(s.bitrate_kbps) == 0) {
        return "bitrate_kbps must be a multiple of 8 from 8 to 192";
    }
    if (s.enabled && s.command.empty()) {
        return "command must not be empty when enabled is on";
    }
    settings = std::move(s);
    return std::string();
}

// Finds the super frames in a stream of bytes. A super frame is taken only when its Fire code, header, access unit CRCs and
// Reed-Solomon bytes are all right; otherwise one byte is dropped and the search goes on. Nothing is repaired.
class SuperFrameStream {
public:
    explicit SuperFrameStream(unsigned bitrate_kbps)
        : bitrate_(bitrate_kbps), size_(dabplus::subchannel_index(bitrate_kbps) * dabplus::kRsLength) {}

    // Adds bytes and appends every complete super frame to `out`.
    void push(const std::uint8_t* data, std::size_t size, std::vector<std::vector<std::uint8_t>>& out) {
        if (size_ == 0) {
            dropped_ += size;
            return;
        }
        buffer_.insert(buffer_.end(), data, data + size);
        std::size_t at = 0;
        dabplus::SuperFrame unpacked;
        while (buffer_.size() - at >= size_) {
            const auto from = buffer_.begin() + static_cast<std::ptrdiff_t>(at);
            std::vector<std::uint8_t> frame(from, from + static_cast<std::ptrdiff_t>(size_));
            if (dabplus::read_super_frame(frame, bitrate_, unpacked).empty()) {
                out.push_back(std::move(frame));
                at += size_;
                ++accepted_;
            } else {
                ++at;
                ++dropped_;
            }
        }
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(at));
    }

    std::size_t frame_bytes() const { return size_; }
    std::size_t accepted() const { return accepted_; }
    std::size_t dropped_bytes() const { return dropped_; }

private:
    unsigned bitrate_;
    std::size_t size_;
    std::vector<std::uint8_t> buffer_;
    std::size_t accepted_ = 0;
    std::size_t dropped_ = 0;
};

// Runs the program and reads its super frames. Reading blocks until the program has written a super frame or ended.
class Process {
public:
    Process() = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    ~Process() { stop(); }

    // An empty string on success. A command that does not exist is only known when it ends: see stop().
    std::string start(const Settings& settings) {
        if (pipe_ != nullptr) {
            return "already running";
        }
        if (!settings.enabled) {
            return "the external encoder is off (enabled = off)";
        }
        if (settings.command.empty() || dabplus::subchannel_index(settings.bitrate_kbps) == 0) {
            return "the settings are not usable";
        }
#ifdef _WIN32
        pipe_ = _popen(settings.command.c_str(), "rb");
#else
        pipe_ = popen(settings.command.c_str(), "r");
#endif
        if (pipe_ == nullptr) {
            return "the program could not be started";
        }
        stream_ = SuperFrameStream(settings.bitrate_kbps);
        return std::string();
    }

    // Appends the next super frames to `out`. False when the program has ended and nothing more will come.
    bool read(std::vector<std::vector<std::uint8_t>>& out) {
        if (pipe_ == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> chunk(stream_.frame_bytes());
        const std::size_t got = std::fread(chunk.data(), 1, chunk.size(), pipe_);
        stream_.push(chunk.data(), got, out);
        return got > 0;
    }

    // Waits for the program to end. The result is 0 when it ended well; -1 when none was running.
    int stop() {
        if (pipe_ == nullptr) {
            return -1;
        }
#ifdef _WIN32
        const int status = _pclose(pipe_);
#else
        const int status = pclose(pipe_);
#endif
        pipe_ = nullptr;
        return status;
    }

    const SuperFrameStream& stream() const { return stream_; }

private:
    std::FILE* pipe_ = nullptr;
    SuperFrameStream stream_{64};
};

}  // namespace synwave::encoder::external
