// =============================================================================
// SYNWAVE - tests/test_front_end_limits.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Boundary and failure cases of the encoder front end that the main tests do not cover: the sample conversion at its edges and
// on refusal, the channel split, the pre-emphasis filter with unusable settings, the configuration text and the shared text
// helpers. All inputs are made up and fixed; no audio is coded.
#include "synwave/audio_input.hpp"
#include "synwave/encoder_config.hpp"
#include "synwave/preemphasis.hpp"
#include "synwave/text_config.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "check.hpp"

namespace {

using synwave::encoder::AudioFormat;
using synwave::encoder::EncoderConfig;
using synwave::encoder::Preemphasis;
using synwave::encoder::SampleFormat;
using synwave::encoder::decode_audio;
using synwave::encoder::parse_encoder_config;
using synwave::encoder::validate;
namespace text = synwave::encoder::text;

// True when the filter refuses these settings with an invalid-argument error.
bool refused(double tau_us, double pole_us, double rate_hz) {
    try {
        Preemphasis filter(tau_us, pole_us, rate_hz);
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

}  // namespace

int main() {
    const double not_a_number = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();

    // ---- Sample conversion at its edges ----------------------------------------------------------------------------------
    {
        std::vector<float> out;
        AudioFormat mono16;
        mono16.channels = 1;

        // 16-bit: the most negative and the least negative code, and the largest positive one.
        const std::vector<std::uint8_t> s16 = {0xFF, 0xFF, 0xFF, 0x7F, 0x01, 0x00};
        CHECK(decode_audio(mono16, s16.data(), s16.size(), out));
        CHECK(out.size() == 3);
        CHECK(out[0] == -1.0F / 32768.0F);
        CHECK(out[1] == 32767.0F / 32768.0F);
        CHECK(out[2] == 1.0F / 32768.0F);

        // 24-bit: -1 and the largest positive code are exact in a float.
        AudioFormat mono24;
        mono24.channels = 1;
        mono24.format = SampleFormat::S24;
        const std::vector<std::uint8_t> s24 = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, 0x00, 0x00, 0x80};
        CHECK(decode_audio(mono24, s24.data(), s24.size(), out));
        CHECK(out.size() == 3);
        CHECK(out[0] == -1.0F / 8388608.0F);
        CHECK(out[1] == 8388607.0F / 8388608.0F);
        CHECK(out[1] < 1.0F);
        CHECK(out[2] == -1.0F);

        // 32-bit float: exactly full scale passes, beyond it is clipped, infinities are refused, -0 and tiny values pass.
        AudioFormat mono32;
        mono32.channels = 1;
        mono32.format = SampleFormat::F32;
        const std::vector<std::uint8_t> edges = {
            0x00, 0x00, 0x80, 0x3F,  // +1.0
            0x00, 0x00, 0x80, 0xBF,  // -1.0
            0x00, 0x00, 0x00, 0xC0,  // -2.0, clipped
            0xFF, 0xFF, 0x7F, 0x7F,  // largest float, clipped
            0xFF, 0xFF, 0x7F, 0xFF,  // lowest float, clipped
            0x00, 0x00, 0x00, 0x80,  // -0.0
            0x01, 0x00, 0x00, 0x00,  // smallest subnormal
        };
        CHECK(decode_audio(mono32, edges.data(), edges.size(), out));
        CHECK(out.size() == 7);
        CHECK(out[0] == 1.0F);
        CHECK(out[1] == -1.0F);
        CHECK(out[2] == -1.0F);
        CHECK(out[3] == 1.0F);
        CHECK(out[4] == -1.0F);
        CHECK(out[5] == 0.0F && std::signbit(out[5]));
        CHECK(out[6] > 0.0F && out[6] < 1e-30F);

        const std::vector<std::uint8_t> positive_infinity = {0x00, 0x00, 0x80, 0x7F};
        const std::vector<std::uint8_t> negative_infinity = {0x00, 0x00, 0x80, 0xFF};
        CHECK(!decode_audio(mono32, positive_infinity.data(), positive_infinity.size(), out));
        CHECK(!decode_audio(mono32, negative_infinity.data(), negative_infinity.size(), out));
        CHECK(out.empty());
    }

    // ---- Refusal leaves nothing behind -----------------------------------------------------------------------------------
    {
        AudioFormat stereo32;
        stereo32.format = SampleFormat::F32;
        // A valid sample, then NaN in the second one: the whole block is refused and `out` is empty, whatever it held before.
        const std::vector<std::uint8_t> late_nan = {0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0xC0, 0x7F};
        std::vector<float> out = {9.0F, 9.0F, 9.0F};
        CHECK(!decode_audio(stereo32, late_nan.data(), late_nan.size(), out));
        CHECK(out.empty());

        // A partial frame clears the earlier content as well.
        AudioFormat stereo24;
        stereo24.format = SampleFormat::S24;
        const std::vector<std::uint8_t> bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0};
        out = {1.0F, 2.0F};
        CHECK(!decode_audio(stereo24, bytes.data(), 3, out));  // one sample of a stereo frame
        CHECK(out.empty());
        CHECK(!decode_audio(stereo24, bytes.data(), 9, out));  // a frame and a half
        CHECK(out.empty());
        CHECK(decode_audio(stereo24, bytes.data(), 6, out));
        CHECK(out.size() == 2);

        // Mono sizes: whole samples only.
        AudioFormat mono16;
        mono16.channels = 1;
        out = {5.0F};
        CHECK(!decode_audio(mono16, bytes.data(), 1, out));
        CHECK(out.empty());
        CHECK(!decode_audio(mono16, bytes.data(), 3, out));
        CHECK(decode_audio(mono16, bytes.data(), 2, out));
        CHECK(out.size() == 1);

        // No bytes at all is valid, with or without a pointer; bytes without a pointer are not.
        out = {5.0F};
        CHECK(decode_audio(mono16, bytes.data(), 0, out));
        CHECK(out.empty());
        CHECK(decode_audio(mono16, nullptr, 0, out));
        CHECK(!decode_audio(mono16, nullptr, 2, out));

        // Channel counts outside 1 and 2 are refused, also with no bytes (and without dividing by a zero frame size).
        AudioFormat none;
        none.channels = 0;
        CHECK(!decode_audio(none, nullptr, 0, out));
        AudioFormat three;
        three.channels = 3;
        CHECK(!decode_audio(three, nullptr, 0, out));
        CHECK(!decode_audio(three, bytes.data(), 6, out));
    }

    // ---- Names and the channel split -------------------------------------------------------------------------------------
    {
        SampleFormat format = SampleFormat::S24;
        CHECK(!synwave::encoder::parse_sample_format("", format));
        CHECK(!synwave::encoder::parse_sample_format("S16", format));
        CHECK(!synwave::encoder::parse_sample_format(" s16", format));
        CHECK(!synwave::encoder::parse_sample_format("f64", format));
        CHECK(format == SampleFormat::S24);  // a refused name does not change the value
        CHECK(synwave::encoder::parse_sample_format("s16", format) && format == SampleFormat::S16);
        CHECK(synwave::encoder::parse_sample_format("f32", format) && format == SampleFormat::F32);

        AudioFormat mono24;
        mono24.channels = 1;
        mono24.format = SampleFormat::S24;
        CHECK(synwave::encoder::frame_bytes(mono24) == 3);
        AudioFormat stereo32;
        stereo32.format = SampleFormat::F32;
        CHECK(synwave::encoder::frame_bytes(stereo32) == 8);

        std::vector<float> left = {1.0F};
        std::vector<float> right = {1.0F};
        // Channel counts that are not 1 or 2 give empty channels, whatever they held.
        synwave::encoder::split_stereo({0.1F, 0.2F}, 0, left, right);
        CHECK(left.empty() && right.empty());
        left = {1.0F};
        right = {1.0F};
        synwave::encoder::split_stereo({0.1F, 0.2F, 0.3F}, 3, left, right);
        CHECK(left.empty() && right.empty());
        // A trailing half frame of a stereo signal is dropped.
        synwave::encoder::split_stereo({0.1F, 0.2F, 0.3F}, 2, left, right);
        CHECK(left.size() == 1 && right.size() == 1);
        CHECK(left[0] == 0.1F && right[0] == 0.2F);
        // Nothing in, nothing out.
        synwave::encoder::split_stereo({}, 2, left, right);
        CHECK(left.empty() && right.empty());
        synwave::encoder::split_stereo({}, 1, left, right);
        CHECK(left.empty() && right.empty());
    }

    // ---- Pre-emphasis with unusable settings -----------------------------------------------------------------------------
    {
        // Rate limit: exactly 96 kHz is accepted, anything below is refused, with a message that names the limit.
        CHECK(!refused(50.0, 4.0, 96000.0));
        CHECK(refused(50.0, 4.0, 95999.0));
        CHECK(refused(75.0, 4.0, 44100.0));
        try {
            Preemphasis low(50.0, 4.0, 48000.0);
            CHECK(false);
        } catch (const std::invalid_argument& error) {
            CHECK(std::string(error.what()) == "pre-emphasis needs a sample rate of 96 kHz or more");
        }
        // With the filter off the rate is not checked, but it must still be a positive number.
        CHECK(!refused(0.0, 4.0, 8000.0));
        CHECK(refused(0.0, 4.0, 0.0));
        CHECK(refused(0.0, 4.0, -48000.0));
        // The pole must be positive, also when the filter is off.
        CHECK(refused(0.0, 0.0, 192000.0));
        CHECK(refused(50.0, 0.0, 192000.0));
        CHECK(refused(50.0, -4.0, 192000.0));
        CHECK(refused(-0.5, 4.0, 192000.0));
        // Numbers that are not finite are refused (they would build a filter that returns NaN or nothing).
        CHECK(refused(not_a_number, 4.0, 192000.0));
        CHECK(refused(50.0, not_a_number, 192000.0));
        CHECK(refused(50.0, 4.0, not_a_number));
        CHECK(refused(infinity, 4.0, 192000.0));
        CHECK(refused(50.0, infinity, 192000.0));
        CHECK(refused(50.0, 4.0, infinity));
        CHECK(refused(0.0, 4.0, infinity));
        CHECK(refused(0.0, not_a_number, 192000.0));
    }

    // ---- Pre-emphasis behaviour in time ----------------------------------------------------------------------------------
    {
        // Reset brings the filter back to the state of a new one: the same input gives the same output, sample by sample.
        Preemphasis used(75.0, 4.0, 192000.0);
        for (int n = 0; n < 100; ++n) {
            used.process(n % 7 == 0 ? 1.0 : -0.3);
        }
        used.reset();
        Preemphasis fresh(75.0, 4.0, 192000.0);
        for (int n = 0; n < 200; ++n) {
            const double x = (n % 5 == 0) ? 0.9 : -0.4;
            CHECK(used.process(x) == fresh.process(x));
        }

        // Reset of a filter that is off changes nothing.
        Preemphasis off(0.0, 4.0, 192000.0);
        off.reset();
        CHECK(!off.enabled() && off.process(-0.75) == -0.75);

        // A single impulse dies away: the response is stable.
        Preemphasis impulse(75.0, 10.0, 192000.0);
        double y = impulse.process(1.0);
        CHECK(std::isfinite(y));
        for (int n = 0; n < 2000; ++n) {
            y = impulse.process(0.0);
            CHECK(std::isfinite(y));
        }
        CHECK(std::abs(y) < 1e-9);

        // A full-scale square wave at half the sample rate (the highest frequency there is) is boosted but stays bounded and
        // finite.
        Preemphasis fast(75.0, 4.0, 192000.0);
        double peak = 0.0;
        for (int n = 0; n < 20000; ++n) {
            y = fast.process(n % 2 == 0 ? 1.0 : -1.0);
            CHECK(std::isfinite(y));
            if (n >= 100) {
                peak = std::max(peak, std::abs(y));
            }
        }
        CHECK(peak > 1.0 && peak < 30.0);
    }

    // ---- Configuration: exact limits -------------------------------------------------------------------------------------
    {
        EncoderConfig config;
        // The lowest and the highest allowed rate are accepted, one step outside them is not.
        CHECK(parse_encoder_config("allowed_sample_rates = 8000, 384000\ninput_sample_rate_hz = 8000\nfm_audio_rate_hz = 384000\n", config)
                  .empty());
        CHECK(config.input.sample_rate_hz == 8000 && config.fm_audio_rate_hz == 384000);
        CHECK(parse_encoder_config("allowed_sample_rates = 7999\n", config) == "allowed_sample_rates must be between 8000 and 384000");
        CHECK(parse_encoder_config("allowed_sample_rates = 384001\n", config) == "allowed_sample_rates must be between 8000 and 384000");
        CHECK(parse_encoder_config("allowed_sample_rates = 4000000\n", config) == "allowed_sample_rates must be between 8000 and 384000");
        // Beyond the number the reader accepts, the line itself is the problem.
        CHECK(parse_encoder_config("input_sample_rate_hz = 4000001\n", config) == "line 1: bad value for input_sample_rate_hz");
        CHECK(parse_encoder_config("fm_audio_rate_hz = 4000001\n", config) == "line 1: bad value for fm_audio_rate_hz");

        // Channel counts: 1 and 2 pass, 0 and 3 are refused by the check, 65 by the reader.
        CHECK(parse_encoder_config("input_channels = 1\n", config).empty() && config.input.channels == 1);
        CHECK(parse_encoder_config("input_channels = 2\n", config).empty() && config.input.channels == 2);
        CHECK(parse_encoder_config("input_channels = 0\n", config) == "input_channels must be 1 or 2");
        CHECK(parse_encoder_config("input_channels = 3\n", config) == "input_channels must be 1 or 2");
        CHECK(parse_encoder_config("input_channels = 64\n", config) == "input_channels must be 1 or 2");
        CHECK(parse_encoder_config("input_channels = 65\n", config) == "line 1: bad value for input_channels");
        CHECK(parse_encoder_config("input_channels = -1\n", config) == "line 1: bad value for input_channels");
        CHECK(parse_encoder_config("input_channels = 1.5\n", config) == "line 1: bad value for input_channels");
        CHECK(parse_encoder_config("input_channels = 0x2\n", config) == "line 1: bad value for input_channels");
        CHECK(parse_encoder_config("input_channels =\n", config) == "line 1: bad value for input_channels");

        // Pole: both ends of 1 to 10 pass, a little outside does not.
        CHECK(parse_encoder_config("preemphasis_pole_us = 1\n", config).empty());
        CHECK(parse_encoder_config("preemphasis_pole_us = 10\n", config).empty());
        CHECK(parse_encoder_config("preemphasis_pole_us = 0.999\n", config) == "preemphasis_pole_us must be between 1 and 10");
        CHECK(parse_encoder_config("preemphasis_pole_us = 10.001\n", config) == "preemphasis_pole_us must be between 1 and 10");
        CHECK(parse_encoder_config("preemphasis_pole_us = 4e0\n", config).empty() && config.preemphasis_pole_us == 4.0);

        // Numbers that are not finite never get through the reader.
        CHECK(parse_encoder_config("preemphasis_us = nan\n", config) == "line 1: bad value for preemphasis_us");
        CHECK(parse_encoder_config("preemphasis_us = inf\n", config) == "line 1: bad value for preemphasis_us");
        CHECK(parse_encoder_config("preemphasis_us = 1e999\n", config) == "line 1: bad value for preemphasis_us");
        CHECK(parse_encoder_config("preemphasis_pole_us = -nan\n", config) == "line 1: bad value for preemphasis_pole_us");
        CHECK(parse_encoder_config("preemphasis_us =\n", config) == "line 1: bad value for preemphasis_us");
        CHECK(parse_encoder_config("preemphasis_us = 5e1\n", config).empty() && config.preemphasis_us == 50.0);

        // Booleans are exact words: lower case only.
        CHECK(parse_encoder_config("fm_enabled = TRUE\n", config) == "line 1: bad value for fm_enabled");
        CHECK(parse_encoder_config("fm_enabled = y\n", config) == "line 1: bad value for fm_enabled");
        CHECK(parse_encoder_config("dab_enabled = yes\n", config).empty() && config.dab_enabled);
        CHECK(parse_encoder_config("dab_enabled = 0\n", config).empty() && !config.dab_enabled);
    }

    // ---- Configuration: the text ------------------------------------------------------------------------------------------
    {
        EncoderConfig config;
        // Windows line ends and blanks around keys and values.
        CHECK(parse_encoder_config("input_channels = 1\r\n  dab_enabled\t=\ton \r\n", config).empty());
        CHECK(config.input.channels == 1 && config.dab_enabled);
        // A repeated key: the last one wins.
        CHECK(parse_encoder_config("input_channels = 1\ninput_channels = 2\n", config).empty() && config.input.channels == 2);
        // Keys are case sensitive and the pair is split at the first '='.
        CHECK(parse_encoder_config("Input_channels = 1\n", config) == "line 1: unknown key Input_channels");
        CHECK(parse_encoder_config("preemphasis_us = =5\n", config) == "line 1: bad value for preemphasis_us");
        // Comment lines and blank lines count in the line numbers; a '#' after a value is not a comment.
        CHECK(parse_encoder_config("# first\n\n   \n# fourth\nnonsense\n", config) == "line 5: expected key = value");
        CHECK(parse_encoder_config("input_format = s16 # note\n", config) == "line 1: bad value for input_format");
        // No newline at the end of the text.
        CHECK(parse_encoder_config("input_channels = 1", config).empty() && config.input.channels == 1);

        // The list of rates: a trailing comma, a missing value and a doubled comma are all refused.
        CHECK(parse_encoder_config("allowed_sample_rates = 48000,\n", config) == "line 1: bad value for allowed_sample_rates");
        CHECK(parse_encoder_config("allowed_sample_rates =\n", config) == "line 1: bad value for allowed_sample_rates");
        CHECK(parse_encoder_config("allowed_sample_rates = 48000,,96000\n", config) == "line 1: bad value for allowed_sample_rates");
        CHECK(parse_encoder_config("allowed_sample_rates = 48000 96000\n", config) == "line 1: bad value for allowed_sample_rates");
        // A rate listed twice is harmless.
        CHECK(parse_encoder_config("allowed_sample_rates = 48000, 192000, 48000\n", config).empty());
        CHECK(config.allowed_sample_rates.size() == 3);
        // The input rate and the FM rate must both be in the list.
        CHECK(parse_encoder_config("allowed_sample_rates = 48000\n", config) == "fm_audio_rate_hz is not in allowed_sample_rates");
        CHECK(parse_encoder_config("allowed_sample_rates = 192000\n", config) == "input_sample_rate_hz is not in allowed_sample_rates");

        // Every refusal, whichever line it comes from, leaves the previous configuration in place.
        CHECK(parse_encoder_config("input_channels = 1\npreemphasis_us = 75\n", config).empty());
        const EncoderConfig kept = config;
        CHECK(!parse_encoder_config("input_channels = 2\nbogus = 1\n", config).empty());
        CHECK(!parse_encoder_config("input_channels = 2\nfm_enabled = false\n", config).empty());
        CHECK(config.input.channels == kept.input.channels && config.preemphasis_us == kept.preemphasis_us);
        CHECK(config.allowed_sample_rates == kept.allowed_sample_rates);
    }

    // ---- Validation of a configuration built in code ----------------------------------------------------------------------
    {
        EncoderConfig c;
        CHECK(!synwave::encoder::needs_resampling([] {
            EncoderConfig same;
            same.input.sample_rate_hz = 192000;
            return same;
        }()));
        c.allowed_sample_rates.clear();
        CHECK(validate(c) == "allowed_sample_rates must not be empty");

        // Pre-emphasis at exactly 96000 passes, at 48000 it does not, unless it is off.
        c = EncoderConfig();
        c.fm_audio_rate_hz = 96000;
        CHECK(validate(c).empty());
        c.fm_audio_rate_hz = 48000;
        CHECK(validate(c) == "pre-emphasis needs fm_audio_rate_hz of 96000 or more");
        c.preemphasis_us = 0.0;
        CHECK(validate(c).empty());

        // A value that is not a number is caught, not let through.
        c = EncoderConfig();
        c.preemphasis_us = not_a_number;
        CHECK(validate(c) == "preemphasis_us must be 0, 50 or 75");
        c = EncoderConfig();
        c.preemphasis_pole_us = not_a_number;
        CHECK(validate(c) == "preemphasis_pole_us must be between 1 and 10");
        c.fm_enabled = false;  // the FM settings are not looked at when the FM path is off
        c.dab_enabled = true;
        CHECK(validate(c).empty());

        // The rate list and the input are checked whichever path is on.
        c = EncoderConfig();
        c.fm_enabled = false;
        c.dab_enabled = true;
        c.input.sample_rate_hz = 22050;
        CHECK(validate(c) == "input_sample_rate_hz is not in allowed_sample_rates");
        c.input.sample_rate_hz = 48000;
        c.input.channels = 0;
        CHECK(validate(c) == "input_channels must be 1 or 2");
        // The message about the paths comes after the ones about the input.
        c.input.channels = 2;
        c.dab_enabled = false;
        CHECK(validate(c) == "at least one of fm_enabled and dab_enabled must be on");
    }

    // ---- The text helpers shared by the readers ---------------------------------------------------------------------------
    {
        CHECK(text::lines_of("").empty());
        CHECK(text::lines_of("\n\n").empty());
        CHECK(text::lines_of("  # indented comment\n").empty());
        const std::vector<text::Line> lines = text::lines_of("\n\n  b = 2 \r\nc");
        CHECK(lines.size() == 2);
        CHECK(lines[0].number == 3 && lines[0].content == "b = 2");
        CHECK(lines[1].number == 4 && lines[1].content == "c");
        CHECK(text::trim(" \t\r ").empty());
        CHECK(text::trim("\nx\n") == "\nx\n");  // a line feed is not a blank here: lines are cut at it before trimming

        std::string key = "unchanged";
        std::string_view value;
        CHECK(!text::split_pair("no equals", key, value));
        CHECK(key == "unchanged");
        CHECK(text::split_pair("=only value", key, value) && key.empty() && value == "only value");
        CHECK(text::split_pair("a == b", key, value) && key == "a" && value == "= b");
        CHECK(text::split_pair("a =", key, value) && value.empty());

        unsigned long whole = 77;
        CHECK(text::to_unsigned("31", 10, 31UL, whole) && whole == 31);
        CHECK(!text::to_unsigned("32", 10, 31UL, whole));
        CHECK(!text::to_unsigned("", 10, 31UL, whole));
        CHECK(!text::to_unsigned("-0", 10, 31UL, whole));
        CHECK(!text::to_unsigned("12ab", 10, 100UL, whole));
        CHECK(!text::to_unsigned("1 2", 10, 100UL, whole));
        CHECK(!text::to_unsigned("99999999999999999999999999", 10, 4000000UL, whole));
        CHECK(text::to_unsigned("0xFF", 16, 255UL, whole) && whole == 255);
        CHECK(text::to_unsigned("ff", 16, 255UL, whole) && whole == 255);
        CHECK(!text::to_unsigned("100", 16, 255UL, whole));
        CHECK(!text::to_unsigned("g", 16, 255UL, whole));
        CHECK(whole == 255);  // refused values leave the output alone

        double number = 1.5;
        CHECK(text::to_double("-2.5e1", number) && number == -25.0);
        CHECK(!text::to_double("", number));
        CHECK(!text::to_double("1.5x", number));
        CHECK(!text::to_double("1e999", number));
        CHECK(!text::to_double("nan", number));
        CHECK(!text::to_double("-inf", number));
        CHECK(number == -25.0);

        CHECK(text::printable(""));
        CHECK(text::printable(" ~"));
        CHECK(!text::printable("a\tb"));
        CHECK(!text::printable(std::string("a") + static_cast<char>(0x7F)));
        CHECK(!text::printable(std::string("a") + static_cast<char>(0x80)));
        CHECK(!text::printable(std::string("a") + static_cast<char>(0x1F)));
    }
    return 0;
}
