// =============================================================================
// SYNWAVE - tests/test_sbr_encoder.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Tables, sizes and limits of the SBR part of the encoder. That a decoder rebuilds the high band from it is checked with an
// independent decoder by tools/sbr_check.py, which only runs in CI.
#include "synwave/aac_encoder.hpp"

#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "check.hpp"

using namespace synwave::encoder;

namespace {

template <std::size_t N>
bool complete(const std::array<sbr::tables::Code, N>& book) {
    double sum = 0.0;
    for (std::size_t i = 0; i < N; ++i) {
        sum += std::pow(2.0, -static_cast<double>(book[i].length));
        for (std::size_t j = 0; j < N; ++j) {
            if (i != j && book[i].length <= book[j].length && (book[j].bits >> (book[j].length - book[i].length)) == book[i].bits) {
                return false;
            }
        }
    }
    return sum == 1.0;
}

// The limits of the bands of each range in use, as a decoder places them.
int test_bands() {
    const sbr::Bands wide = sbr::bands(sbr::header_for(2, 80));
    CHECK((wide.high == std::vector<unsigned>{22, 23, 25, 27, 29, 31, 33, 35, 37, 40, 43, 46, 49}));
    CHECK((wide.low == std::vector<unsigned>{22, 25, 29, 33, 37, 43, 49}));
    CHECK((wide.noise == std::vector<unsigned>{22, 33, 49}));
    CHECK((sbr::bands(sbr::header_for(2, 64)).high == std::vector<unsigned>{20, 21, 23, 25, 27, 29, 31, 33, 35, 38, 41}));
    // The second model starts the high band lower at these rates; the first one as before.
    CHECK(sbr::crossover_hz(sbr::header_for(2, 48)) < sbr::crossover_hz(sbr::header_for(2, 48, 48000, false)));
    CHECK((sbr::bands(sbr::header_for(2, 48, 48000, false)).high ==
           std::vector<unsigned>{18, 19, 20, 21, 23, 25, 27, 29, 31, 33, 36, 40, 45}));
    CHECK((sbr::bands(sbr::header_for(2, 32)).high ==
           std::vector<unsigned>{17, 18, 19, 20, 22, 24, 26, 28, 30, 32, 34, 37, 41}));
    CHECK(sbr::crossover_hz(sbr::header_for(1, 32)) == 7500.0);
    for (unsigned rate = 8; rate <= 192; rate += 8) {
        for (unsigned channels = 1; channels <= 2; ++channels) {
            const sbr::Bands b = sbr::bands(sbr::header_for(channels, rate));
            CHECK(b.high.front() <= 32 && b.high.back() <= 64 && b.high.back() - b.high.front() <= 32);
            CHECK(b.noise.front() == b.high.front() && b.noise.back() == b.high.back());
        }
    }
    return 0;
}

int test_downsampler() {
    for (const double hz : {1000.0, 9000.0, 15000.0}) {
        sbr::Downsampler down;
        std::array<float, sbr::kFrame> in{};
        std::array<float, sbr::kCoreFrame> out{};
        double energy = 0.0;
        for (std::size_t frame = 0; frame < 3; ++frame) {
            for (std::size_t n = 0; n < sbr::kFrame; ++n) {
                in[n] = static_cast<float>(0.5 * std::sin(2.0 * sbr::kPiSbr * hz * static_cast<double>(frame * sbr::kFrame + n) / 48000.0));
            }
            down.process(in.data(), out.data());
            for (std::size_t n = 0; frame > 0 && n < sbr::kCoreFrame; ++n) {
                energy += static_cast<double>(out[n]) * out[n];
            }
        }
        const double peak = std::sqrt(2.0 * energy / (2.0 * sbr::kCoreFrame));  // of the sinusoid
        CHECK(hz > 12000.0 ? peak < 0.005 : std::abs(peak - 0.5) < 0.01);
    }
    return 0;
}

// What is left of a subband after its past: nothing for a steady sinusoid, a good part of it for noise.
int test_tonality() {
    const sbr::Analysis bank;
    std::vector<sbr::Analysis::Column> tone;
    std::vector<sbr::Analysis::Column> noise;
    std::vector<float> x(sbr::kWindow + 64 * sbr::kColumns);
    for (std::size_t n = 0; n < x.size(); ++n) {
        x[n] = static_cast<float>(0.4 * std::sin(2.0 * sbr::kPiSbr * 1000.0 * static_cast<double>(n) / 48000.0));
    }
    for (std::size_t c = 0; c < sbr::kColumns; ++c) {
        tone.push_back(bank.column(x.data() + 64 * c));
    }
    unsigned state = 3;
    for (float& v : x) {
        state = state * 1103515245U + 12345U;
        v = static_cast<float>((state >> 16) % 2001) / 1000.0F - 1.0F;
    }
    for (std::size_t c = 0; c < sbr::kColumns; ++c) {
        noise.push_back(bank.column(x.data() + 64 * c));
    }
    CHECK(sbr::detail::residual(tone, 2) < 0.01);
    double sum = 0.0;
    for (std::size_t k = 4; k < 60; ++k) {
        sum += sbr::detail::residual(noise, k);
    }
    CHECK(sum / 56.0 > 0.5 * bank.noise_residual() && sum / 56.0 < 1.5 * bank.noise_residual());
    return 0;
}

// The fill element says its own length.
int test_fill_element() {
    sbr::Encoder encoder(2, 48);
    std::vector<float> pcm(sbr::kFrame * 2);
    std::array<float, 2 * sbr::kCoreFrame> core{};
    unsigned state = 7;
    for (int frame = 0; frame < 6; ++frame) {
        for (std::size_t n = 0; n < pcm.size(); ++n) {
            state = state * 1103515245U + 12345U;
            const float noise = static_cast<float>((state >> 16) % 2001) / 1000.0F - 1.0F;
            pcm[n] = frame == 4 && n > pcm.size() / 2 ? noise : 0.001F * noise;  // a transient
        }
        if (frame == 5) {
            pcm[0] = std::numeric_limits<float>::quiet_NaN();
            pcm[1] = std::numeric_limits<float>::infinity();
        }
        const aac::BitWriter w = encoder.process(pcm.data(), core.data());
        const auto& bytes = w.bytes();
        CHECK((bytes.at(0) >> 5) == sbr::kIdFill);
        unsigned count = (bytes[0] >> 1) & 15U;
        unsigned head = 7;
        if (count == 15) {
            count += static_cast<unsigned>(((bytes[0] & 1U) << 7) | (bytes[1] >> 1)) - 1U;
            head = 15;
        }
        CHECK(w.bits() == head + 8U * count);
        for (const float v : core) {
            CHECK(std::isfinite(v));
        }
    }
    return 0;
}

int test_super_frames() {
    aac::SuperFrameEncoder encoder;
    CHECK(encoder.configure(32000, true, 48, true).empty() && !encoder.params().dac_48k);
    CHECK(encoder.configure(48000, true, 16, true).empty());  // the lowest stereo rate that fits
    CHECK(!encoder.configure(48000, true, 8, true).empty());
    for (const unsigned bitrate : {24U, 32U, 48U, 64U, 96U}) {
        for (const bool stereo : {false, true}) {
            CHECK(encoder.configure(48000, stereo, bitrate, true).empty());
            CHECK(encoder.params().sbr && encoder.samples() == 5760);
            std::vector<float> pcm(encoder.samples() * (stereo ? 2 : 1));
            unsigned state = bitrate;
            for (int round = 0; round < 4; ++round) {
                for (float& v : pcm) {
                    state = state * 1103515245U + 12345U;
                    v = round == 0 ? 0.0F : static_cast<float>((state >> 16) % 2001) / 1000.0F - 1.0F;
                }
                std::vector<std::uint8_t> frame;
                CHECK(encoder.encode(pcm.data(), {}, frame).empty());
                CHECK(frame.size() == 15U * bitrate);
                dabplus::SuperFrame read;
                CHECK(dabplus::read_super_frame(frame, bitrate, read).empty());
                CHECK(read.params.sbr && read.params.stereo == stereo && read.aus.size() == 3);
            }
        }
    }
    // At 48 kbit/s and below SBR is used whether it is asked for or not; above, only when asked for.
    for (const unsigned bitrate : {24U, 40U, 48U}) {
        CHECK(encoder.configure(48000, true, bitrate, false).empty());
        CHECK(encoder.params().sbr);
        std::vector<float> pcm(encoder.samples() * 2);
        std::vector<std::uint8_t> frame;
        CHECK(encoder.encode(pcm.data(), {}, frame).empty());
        dabplus::SuperFrame read;
        CHECK(dabplus::read_super_frame(frame, bitrate, read).empty());
        CHECK(read.params.sbr);
    }
    CHECK(encoder.configure(32000, true, 48, false).empty() && encoder.params().sbr);  // at 32000 too
    CHECK(!encoder.configure(44100, true, 48, false).empty());
    CHECK(encoder.configure(48000, true, 56, false).empty() && !encoder.params().sbr);
    CHECK(encoder.configure(48000, true, 128).empty());
    CHECK(!encoder.params().sbr && encoder.samples() == 5760);
    return 0;
}

}  // namespace

int main() {
    CHECK(complete(sbr::tables::kEnvelopeFine));
    CHECK(complete(sbr::tables::kEnvelopeCoarse));
    int result = test_bands();
    result = result != 0 ? result : test_downsampler();
    result = result != 0 ? result : test_tonality();
    result = result != 0 ? result : test_fill_element();
    result = result != 0 ? result : test_super_frames();
    return result;
}
