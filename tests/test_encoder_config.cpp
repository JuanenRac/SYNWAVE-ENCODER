// =============================================================================
// SYNWAVE - tests/test_encoder_config.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/encoder_config.hpp"

#include <string>

#include "check.hpp"

#ifndef SYNWAVE_ENCODER_EXAMPLE_CONF
#error "SYNWAVE_ENCODER_EXAMPLE_CONF must name docs/examples/encoder.conf"
#endif

int main() {
    using synwave::encoder::EncoderConfig;
    using synwave::encoder::SampleFormat;
    using synwave::encoder::parse_encoder_config;
    using synwave::encoder::validate;

    // The defaults are valid and conservative: FM only, 50 us, 48 kHz stereo 16-bit in, 192 kHz FM path.
    EncoderConfig defaults;
    CHECK(validate(defaults).empty());
    CHECK(defaults.fm_enabled && !defaults.dab_enabled);
    CHECK(defaults.preemphasis_us == 50.0);
    CHECK(defaults.input.sample_rate_hz == 48000 && defaults.input.channels == 2 && defaults.input.format == SampleFormat::S16);
    CHECK(synwave::encoder::needs_resampling(defaults));

    // An empty text keeps the defaults.
    EncoderConfig config;
    CHECK(parse_encoder_config("", config).empty());
    CHECK(config.fm_audio_rate_hz == 192000);

    // Values are read.
    CHECK(parse_encoder_config("# comment\ninput_sample_rate_hz = 44100\ninput_channels = 1\ninput_format = f32\n"
                               "preemphasis_us = 75\ndab_enabled = true\nallowed_sample_rates = 32000, 44100, 48000, 192000\n",
                               config)
              .empty());
    CHECK(config.input.sample_rate_hz == 44100 && config.input.channels == 1 && config.input.format == SampleFormat::F32);
    CHECK(config.preemphasis_us == 75.0 && config.dab_enabled);
    CHECK(config.allowed_sample_rates.size() == 4);
    CHECK(config.allowed_sample_rates[1] == 44100);

    // Pre-emphasis off: any FM rate works.
    CHECK(parse_encoder_config("preemphasis_us = 0\nfm_audio_rate_hz = 48000\n", config).empty());
    CHECK(config.fm_audio_rate_hz == 48000);

    // Bad texts leave the configuration as it was and say where.
    const EncoderConfig before = config;
    CHECK(parse_encoder_config("input_channels = 6\n", config) == "input_channels must be 1 or 2");
    CHECK(config.fm_audio_rate_hz == before.fm_audio_rate_hz);
    CHECK(parse_encoder_config("input_sample_rate_hz = 22050\n", config) == "input_sample_rate_hz is not in allowed_sample_rates");
    CHECK(parse_encoder_config("preemphasis_us = 60\n", config) == "preemphasis_us must be 0, 50 or 75");
    CHECK(parse_encoder_config("fm_audio_rate_hz = 48000\n", config) == "pre-emphasis needs fm_audio_rate_hz of 96000 or more");
    CHECK(parse_encoder_config("fm_enabled = false\n", config) == "at least one of fm_enabled and dab_enabled must be on");
    CHECK(parse_encoder_config("input_format = mp3\n", config) == "line 1: bad value for input_format");
    CHECK(parse_encoder_config("\n\nmystery = 1\n", config) == "line 3: unknown key mystery");
    CHECK(parse_encoder_config("no equals sign\n", config) == "line 1: expected key = value");
    CHECK(parse_encoder_config("allowed_sample_rates = 48000, abc\n", config) == "line 1: bad value for allowed_sample_rates");
    CHECK(parse_encoder_config("allowed_sample_rates = 100\n", config) == "allowed_sample_rates must be between 8000 and 384000");
    CHECK(parse_encoder_config("preemphasis_pole_us = 50\n", config) == "preemphasis_pole_us must be between 1 and 10");

    // A DAB-only configuration needs no FM settings.
    EncoderConfig dab_only;
    dab_only.fm_enabled = false;
    dab_only.dab_enabled = true;
    dab_only.preemphasis_us = 60.0;
    CHECK(validate(dab_only).empty());

    // The example configuration shipped in docs/ is valid.
    EncoderConfig example;
    CHECK(parse_encoder_config(synwave::test::read_file(SYNWAVE_ENCODER_EXAMPLE_CONF), example).empty());
    CHECK(example.fm_enabled);
    return 0;
}
