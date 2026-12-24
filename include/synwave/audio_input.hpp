// =============================================================================
// SYNWAVE - include/synwave/audio_input.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace synwave::encoder {

// The interface through which audio enters the encoder: interleaved little-endian PCM, mono or stereo.
enum class SampleFormat { S16, S24, F32 };

constexpr unsigned kMostChannels = 8;  // that an input can have before the down-mix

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
// when the format has no or more than eight channels, the bytes are not a whole number of frames, or a float sample is not finite.
// Float samples beyond full scale are clipped to it.
inline bool decode_audio(const AudioFormat& format, const std::uint8_t* data, std::size_t size, std::vector<float>& out) {
    out.clear();
    if (format.channels < 1 || format.channels > kMostChannels) {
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

// Interleaved audio of 3 to 8 channels down to two, after ITU-R BS.775: centre and surrounds 3 dB down, the low frequency
// channel left out, and the result scaled so that full scale on every channel cannot clip. The order is the one of WAV files:
// 3: L R C. 4: L R Ls Rs. 5: L R C Ls Rs. 6: L R C LFE Ls Rs. 7: L R C LFE Cs Ls Rs. 8: L R C LFE Lb Rb Ls Rs.
inline std::vector<float> downmix_to_stereo(const std::vector<float>& interleaved, unsigned channels) {
    constexpr float kDown = 0.7071F;
    constexpr float kHalf = 0.5F;
    std::array<std::array<float, kMostChannels>, 2> weight{};
    weight[0][0] = 1.0F;
    weight[1][1] = 1.0F;
    const auto both = [&weight](unsigned c, float w) { weight[0][c] = weight[1][c] = w; };
    const auto sides = [&weight](unsigned left, float w) {
        weight[0][left] = w;
        weight[1][left + 1] = w;
    };
    if (channels == 3) {
        both(2, kDown);
    } else if (channels == 4) {
        sides(2, kDown);
    } else if (channels == 5) {
        both(2, kDown);
        sides(3, kDown);
    } else if (channels == 6) {
        both(2, kDown);
        sides(4, kDown);
    } else if (channels == 7) {
        both(2, kDown);
        both(4, kHalf);
        sides(5, kDown);
    } else if (channels == 8) {
        both(2, kDown);
        sides(4, kDown);
        sides(6, kDown);
    }
    float total = 0.0F;
    for (const float w : weight[0]) {
        total += w;
    }
    std::vector<float> out;
    out.reserve(interleaved.size() / channels * 2);
    for (std::size_t at = 0; at + channels <= interleaved.size(); at += channels) {
        for (const auto& row : weight) {
            float sum = 0.0F;
            for (unsigned c = 0; c < channels; ++c) {
                sum += row[c] * interleaved[at + c];
            }
            out.push_back(sum / total);
        }
    }
    return out;
}

// Interleaved audio of 1 to 8 channels as `to` (1 or 2) channels: a mono signal goes to both sides, two channels are
// averaged to one, and more are mixed down first.
inline std::vector<float> remix(const std::vector<float>& interleaved, unsigned from, unsigned to) {
    std::vector<float> two = from > 2 ? downmix_to_stereo(interleaved, from) : interleaved;
    const unsigned have = from > 2 ? 2 : from;
    if (have == to) {
        return two;
    }
    std::vector<float> out;
    if (have == 1) {
        for (const float v : two) {
            out.push_back(v);
            out.push_back(v);
        }
    } else {
        for (std::size_t i = 0; i + 1 < two.size(); i += 2) {
            out.push_back((two[i] + two[i + 1]) / 2.0F);
        }
    }
    return out;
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
