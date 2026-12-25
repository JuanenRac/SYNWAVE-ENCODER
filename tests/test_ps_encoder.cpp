// =============================================================================
// SYNWAVE - tests/test_ps_encoder.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Parametric stereo (HE-AAC v2): the parameters of known signals, the code books and the super frames. What a decoder gives
// back is measured by tools/sbr_check.py.
#include <cstdint>
#include <vector>

#include "synwave/aac_encoder.hpp"
#include "synwave/ps_encoder.hpp"

#include "check.hpp"

using namespace synwave::encoder;

namespace {

template <std::size_t N>
bool complete(const std::array<aac::tables::Code, N>& book) {
    double sum = 0.0;
    for (const auto& code : book) {
        sum += std::ldexp(1.0, -static_cast<int>(code.length));
    }
    return sum == 1.0;
}

std::uint32_t seed = 1;
float noise() {
    seed = seed * 1103515245U + 12345U;
    return static_cast<float>((seed >> 16) % 2001) / 4000.0F - 0.25F;
}

// The parameters after eight frames of the pair that `pair` gives.
template <class Pair>
ps::Parameters settled(Pair pair, std::vector<float>& mono) {
    ps::Encoder encoder;
    ps::Parameters out;
    std::vector<float> pcm(2 * sbr::kFrame);
    mono.assign(sbr::kFrame, 0.0F);
    for (int frame = 0; frame < 8; ++frame) {
        for (std::size_t n = 0; n < sbr::kFrame; ++n) {
            pair(pcm[2 * n], pcm[2 * n + 1]);
        }
        out = encoder.process(pcm.data(), mono.data());
    }
    return out;
}

int test_parameters() {
    std::vector<float> mono;
    const ps::Parameters same = settled([](float& l, float& r) { l = r = noise(); }, mono);
    for (std::size_t b = 0; b < ps::kParameterBands; ++b) {
        CHECK(same.iid[b] == 0 && same.icc[b] == 0);
    }
    const ps::Parameters left = settled([](float& l, float& r) { l = noise(); r = 0.0F; }, mono);
    for (std::size_t b = 0; b < ps::kParameterBands; ++b) {
        CHECK(left.iid[b] == 7 && left.icc[b] == 0);
    }
    // half the amplitude on the right: 6 dB, the step of 7 dB
    const ps::Parameters louder = settled([](float& l, float& r) { l = noise(); r = 0.5F * l; }, mono);
    const ps::Parameters apart = settled([](float& l, float& r) { l = noise(); r = noise(); }, mono);
    const ps::Parameters opposite = settled([](float& l, float& r) { l = noise(); r = -l; }, mono);
    for (std::size_t b = 2; b < ps::kParameterBands; ++b) {
        CHECK(louder.iid[b] == 3 && louder.icc[b] == 0);
        CHECK(apart.iid[b] >= -1 && apart.iid[b] <= 1 && apart.icc[b] >= 3 && apart.icc[b] <= 6);
        CHECK(opposite.icc[b] == 7);
    }
    return 0;
}

// The down-mix keeps the level of two sides that are not alike.
int test_down_mix() {
    std::vector<float> mono;
    settled([](float& l, float& r) { l = noise(); r = noise(); }, mono);
    double power = 0.0;
    for (const float v : mono) {
        power += static_cast<double>(v) * v;
    }
    power /= static_cast<double>(mono.size());
    CHECK(power > 0.8 * 0.25 * 0.25 / 3.0 && power < 1.2 * 0.25 * 0.25 / 3.0);
    return 0;
}

// Sides in opposite phase keep their level in the down-mix (the plain one loses them), and twenty bands are written when asked.
int test_opposite_phase() {
    for (const bool aligned : {true, false}) {
        ps::Encoder encoder(ps::kFineParameterBands, aligned);
        std::vector<float> pcm(2 * sbr::kFrame);
        std::vector<float> mono(sbr::kFrame);
        ps::Parameters out;
        for (int frame = 0; frame < 4; ++frame) {
            for (std::size_t n = 0; n < sbr::kFrame; ++n) {
                pcm[2 * n] = noise();
                pcm[2 * n + 1] = -pcm[2 * n];
            }
            out = encoder.process(pcm.data(), mono.data());
        }
        CHECK(out.bands == ps::kFineParameterBands && out.icc[ps::kFineParameterBands - 1] == 7);
        double power = 0.0;
        for (const float v : mono) {
            power += static_cast<double>(v) * v;
        }
        power /= static_cast<double>(mono.size());
        CHECK(aligned ? power > 0.7 * 0.25 * 0.25 / 3.0 : power < 1e-9);
    }
    return 0;
}

int test_super_frames() {
    aac::SuperFrameEncoder encoder;
    CHECK(!encoder.configure(48000, true, 64, false, true).empty());
    CHECK(!encoder.configure(48000, false, 48, true, true).empty());
    for (const unsigned bitrate : {24U, 32U, 48U, 64U}) {
        CHECK(encoder.configure(48000, true, bitrate, true, true).empty());
        CHECK(encoder.params().sbr && encoder.params().ps && !encoder.params().stereo && encoder.samples() == 5760);
        std::vector<float> pcm(encoder.samples() * 2);
        for (int round = 0; round < 4; ++round) {
            for (float& v : pcm) {
                v = round == 0 ? 0.0F : noise() * 4.0F;
            }
            std::vector<std::uint8_t> frame;
            CHECK(encoder.encode(pcm.data(), {}, frame).empty());
            CHECK(frame.size() == 15U * bitrate);
            dabplus::SuperFrame read;
            CHECK(dabplus::read_super_frame(frame, bitrate, read).empty());
            CHECK(read.params.sbr && read.params.ps && !read.params.stereo && read.aus.size() == 3);
        }
    }
    return 0;
}

}  // namespace

int main() {
    CHECK(complete(ps::tables::kIidCoarse));
    CHECK(complete(ps::tables::kIcc));
    int result = test_parameters();
    result = result != 0 ? result : test_down_mix();
    result = result != 0 ? result : test_opposite_phase();
    result = result != 0 ? result : test_super_frames();
    return result;
}
