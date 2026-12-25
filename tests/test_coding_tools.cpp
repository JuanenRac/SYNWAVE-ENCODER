// =============================================================================
// SYNWAVE - tests/test_coding_tools.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "check.hpp"
#include "synwave/aac_encoder.hpp"

using namespace synwave::encoder;

namespace {

enum class Signal { Clicks, Pulses, Tone };

// Stereo test audio at 48 kHz. Clicks: a low tone, a high tone on the left only and a click of noise now and then. Pulses:
// noise that swells and dies away within each long frame, which temporal noise shaping is for. Tone: a low rumble of noise
// and one steady tone high above it, which the copy of the low band misses.
std::vector<float> audio(std::size_t frames, Signal signal) {
    std::vector<float> out;
    std::uint32_t state = 1;
    double rumble = 0.0;
    for (std::size_t n = 0; n < frames; ++n) {
        state = state * 1103515245U + 12345U;
        const double noise = static_cast<double>((state >> 16) & 0xFFFU) / 4096.0 - 0.5;
        const double click = n % 7000 < 200 ? 0.6 * noise : 0.002 * noise;
        const double low = 0.2 * std::sin(synwave::test::kTwoPi * 440.0 * static_cast<double>(n) / 48000.0);
        const double high = 0.1 * std::sin(synwave::test::kTwoPi * 11000.0 * static_cast<double>(n) / 48000.0);
        if (signal == Signal::Pulses) {
            const double pulse = noise * (0.02 + 0.6 * std::exp(-static_cast<double>(n % 640) / 90.0));
            out.push_back(static_cast<float>(pulse));
            out.push_back(static_cast<float>(pulse));
            continue;
        }
        if (signal == Signal::Tone) {
            rumble += 0.2 * (noise - rumble);
            const double tone = 0.1 * std::sin(synwave::test::kTwoPi * 11060.0 * static_cast<double>(n) / 48000.0);
            out.push_back(static_cast<float>(0.3 * rumble + tone));
            out.push_back(static_cast<float>(0.3 * rumble + tone));
            continue;
        }
        out.push_back(static_cast<float>(low + high + click));
        out.push_back(static_cast<float>(low + 0.5 * click));
    }
    return out;
}

// The super frames of the audio; empty on any error.
std::vector<std::uint8_t> code(unsigned bitrate, bool sbr, const CodingTools& tools, Signal signal = Signal::Clicks,
                               std::size_t super_frames = 12) {
    aac::SuperFrameEncoder encoder;
    if (!encoder.configure(48000, true, bitrate, sbr, false, true, true, false, tools).empty()) {
        return {};
    }
    const std::vector<float> pcm = audio(encoder.samples() * super_frames, signal);
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < super_frames; ++i) {
        std::vector<std::uint8_t> frame;
        if (!encoder.encode(pcm.data() + i * encoder.samples() * 2, {}, frame).empty()) {
            return {};
        }
        dabplus::SuperFrame read;
        if (!dabplus::read_super_frame(frame, bitrate, read).empty()) {
            return {};
        }
        out.insert(out.end(), frame.begin(), frame.end());
    }
    return out;
}

}  // namespace

int main() {
    // Temporal noise shaping: the filter of a decoder gives back the spectrum that was taken apart.
    std::vector<double> x(960, 0.0);
    for (std::size_t n = 40; n < 700; ++n) {
        x[n] = 1000.0 * std::cos(0.9 * static_cast<double>(n)) + 30.0 * std::sin(2.3 * static_cast<double>(n));
    }
    const std::vector<double> original = x;
    const aac::tns::Filter filter = aac::tns::shape(x, 64, 640, 30);
    CHECK(filter.order > 0 && filter.order <= aac::tns::kMaxOrder && filter.length == 30);
    const auto a = aac::tns::prediction_of(filter);
    std::vector<double> back = x;
    double before = 0.0;
    double after = 0.0;
    for (std::size_t n = 64; n < 640; ++n) {
        for (unsigned i = 1; i <= filter.order && n >= 64 + i; ++i) {
            back[n] -= a[i] * back[n - i];
        }
        CHECK(std::abs(back[n] - original[n]) < 1e-6);
        before += original[n] * original[n];
        after += x[n] * x[n];
    }
    CHECK(after < before / aac::tns::kLeastGain);
    CHECK(aac::tns::noise_gain(a, filter.order) >= 1.0);
    for (std::size_t n = 0; n < 960; ++n) {
        CHECK((n >= 64 && n < 640) || x[n] == original[n]);
    }
    for (int i = -8; i <= 7; ++i) {
        CHECK(aac::tns::index_of(aac::tns::value_of(i)) == i);
    }
    aac::BitWriter written;
    aac::tns::write(written, filter);
    CHECK(written.bits() == 2 + 1 + 6 + 5 + 1 + 1 + 4 * filter.order);

    // The time grid of an attack at every slot: a border there, at most four envelopes, and steps that the syntax can write
    // from the start of the frame for an even slot and from its end for an odd one.
    for (unsigned attack = 1; attack <= 13; ++attack) {
        const std::vector<unsigned> grid = sbr::detail::grid_of(attack);
        CHECK(grid.size() >= 3 && grid.size() <= 5 && grid.front() == 0 && grid.back() == sbr::kSlots);
        CHECK(std::find(grid.begin(), grid.end(), attack) != grid.end());
        for (std::size_t i = 0; i + 1 < grid.size(); ++i) {
            CHECK(grid[i + 1] > grid[i]);
            const bool free_end = attack % 2 == 0 ? i + 2 == grid.size() : i == 0;
            const unsigned step = grid[i + 1] - grid[i];
            CHECK(free_end || (step >= 2 && step <= 8 && step % 2 == 0));
        }
    }
    std::array<double, sbr::kSlots> slots{};
    slots.fill(1.0);
    CHECK(sbr::ChannelAnalyser::attack_of(slots, 1.0, 0.1) == 0);
    slots[6] = 50.0;
    CHECK(sbr::ChannelAnalyser::attack_of(slots, 1.0, 0.1) == 6);

    // Every tool changes the stream it belongs to, gives valid super frames of the same size, and none of them is on by
    // default.
    for (int tool = 0; tool < 4; ++tool) {
        CodingTools tools;
        tools.tns = tool == 0;
        tools.harmonics = tool == 1;
        tools.transients = tool == 2;
        tools.coupling = tool == 3;
        const Signal signal = tool == 0 ? Signal::Pulses : tool == 1 ? Signal::Tone : Signal::Clicks;
        const std::vector<std::uint8_t> plain = code(64, true, CodingTools{}, signal);
        const std::vector<std::uint8_t> with = code(64, true, tools, signal);
        CHECK(!plain.empty() && with.size() == plain.size() && with != plain);
    }
    CodingTools only_tns;
    only_tns.tns = true;
    const std::vector<std::uint8_t> lc = code(128, false, CodingTools{}, Signal::Pulses);
    const std::vector<std::uint8_t> shaped = code(128, false, only_tns, Signal::Pulses);
    CHECK(!lc.empty() && shaped.size() == lc.size() && shaped != lc);
    CodingTools all{true, true, true, true};
    for (const unsigned bitrate : {24U, 48U, 80U}) {
        CHECK(!code(bitrate, true, all).empty());
    }
    // The headers in the first access unit only: a valid stream of the same size that differs, and fewer bits without them.
    CodingTools once;
    once.header_once = true;
    const std::vector<std::uint8_t> every = code(48, true, CodingTools{});
    const std::vector<std::uint8_t> one_header = code(48, true, once);
    CHECK(!every.empty() && one_header.size() == every.size() && one_header != every);
    CHECK(ps::data_of(ps::Parameters{}, false).bits() + 9 == ps::data_of(ps::Parameters{}).bits());
    // Parametric stereo with phases: a valid stream that differs from the one without, and only with the tool.
    const auto stereo_image = [](bool phase) {
        aac::SuperFrameEncoder encoder;
        CodingTools tools;
        tools.phase = phase;
        std::vector<std::uint8_t> out;
        if (!encoder.configure(48000, true, 32, true, true, true, true, false, tools).empty()) {
            return out;
        }
        std::vector<float> pcm(encoder.samples() * 2);
        for (std::size_t n = 0; n < encoder.samples(); ++n) {
            pcm[2 * n] = static_cast<float>(0.3 * std::sin(synwave::test::kTwoPi * 300.0 * static_cast<double>(n) / 48000.0));
            pcm[2 * n + 1] = static_cast<float>(0.3 * std::cos(synwave::test::kTwoPi * 300.0 * static_cast<double>(n) / 48000.0));
        }
        for (int i = 0; i < 4; ++i) {
            std::vector<std::uint8_t> frame;
            if (!encoder.encode(pcm.data(), {}, frame).empty()) {
                return std::vector<std::uint8_t>{};
            }
            out.insert(out.end(), frame.begin(), frame.end());
        }
        return out;
    };
    const std::vector<std::uint8_t> without = stereo_image(false);
    const std::vector<std::uint8_t> with_phase = stereo_image(true);
    CHECK(!without.empty() && with_phase.size() == without.size() && with_phase != without);
    ps::Parameters phased;
    phased.bands = ps::kFineParameterBands;
    const std::size_t plain_bits = ps::data_of(phased).bits();
    phased.phase = true;
    // Extension of zero phases: count, id, enable, two flags, twenty-two one bit words and the reserved bit, in whole bytes.
    CHECK(ps::data_of(phased).bits() == plain_bits + 4 + 8 * 4);
    return 0;
}
