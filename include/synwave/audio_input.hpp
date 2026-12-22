// =============================================================================
// SYNWAVE - include/synwave/audio_input.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace synwave::encoder {

// The interface through which audio enters the encoder: interleaved little-endian PCM, mono or stereo.
enum class SampleFormat { S16, S24, F32 };

struct AudioFormat {
    std::uint32_t sample_rate_hz = 48000;
    unsigned channels = 2;
    SampleFormat format = SampleFormat::S16;
};

constexpr std::size_t bytes_per_sample(SampleFormat format) {
    switch (format) {
        case SampleFormat::S16:
            return 2;
        case SampleFormat::S24:
            return 3;
        case SampleFormat::F32:
            return 4;
    }
    return 0;
}

constexpr std::size_t frame_bytes(const AudioFormat& format) { return bytes_per_sample(format.format) * format.channels; }

inline bool parse_sample_format(std::string_view name, SampleFormat& out) {
    if (name == "s16") {
        out = SampleFormat::S16;
    } else if (name == "s24") {
        out = SampleFormat::S24;
    } else if (name == "f32") {
        out = SampleFormat::F32;
    } else {
        return false;
    }
    return true;
}

// Converts `size` bytes of interleaved samples to floats between -1 and +1 (same interleaving). False, with `out` left empty,
// when the format has no or more than two channels, the bytes are not a whole number of frames, or a float sample is not finite.
// Float samples beyond full scale are clipped to it.
inline bool decode_audio(const AudioFormat& format, const std::uint8_t* data, std::size_t size, std::vector<float>& out) {
    out.clear();
    if (format.channels < 1 || format.channels > 2) {
        return false;
    }
    const std::size_t width = bytes_per_sample(format.format);
    const std::size_t frame = frame_bytes(format);
    if (size % frame != 0 || (size != 0 && data == nullptr)) {
        return false;
    }
    const std::size_t count = size / width;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* p = data + i * width;
        switch (format.format) {
            case SampleFormat::S16: {
                const std::uint32_t raw = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8);
                const std::int32_t value = raw >= 0x8000U ? static_cast<std::int32_t>(raw) - 0x10000 : static_cast<std::int32_t>(raw);
                out.push_back(static_cast<float>(value) / 32768.0F);
                break;
            }
            case SampleFormat::S24: {
                const std::uint32_t raw = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                                          (static_cast<std::uint32_t>(p[2]) << 16);
                const std::int32_t value = raw >= 0x800000U ? static_cast<std::int32_t>(raw) - 0x1000000 : static_cast<std::int32_t>(raw);
                out.push_back(static_cast<float>(value) / 8388608.0F);
                break;
            }
            case SampleFormat::F32: {
                const std::uint32_t raw = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                                          (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
                float value = 0.0F;
                std::memcpy(&value, &raw, sizeof value);
                if (!std::isfinite(value)) {
                    out.clear();
                    return false;
                }
                out.push_back(value > 1.0F ? 1.0F : (value < -1.0F ? -1.0F : value));
                break;
            }
        }
    }
    return true;
}

// Left and right channels of interleaved floats; a mono signal is sent to both.
inline void split_stereo(const std::vector<float>& interleaved, unsigned channels, std::vector<float>& left, std::vector<float>& right) {
    left.clear();
    right.clear();
    if (channels == 1) {
        left = interleaved;
        right = interleaved;
        return;
    }
    if (channels != 2) {
        return;
    }
    for (std::size_t i = 0; i + 1 < interleaved.size(); i += 2) {
        left.push_back(interleaved[i]);
        right.push_back(interleaved[i + 1]);
    }
}

}  // namespace synwave::encoder
