// =============================================================================
// SYNWAVE - tests/test_processor_settings.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include <limits>
#include <string>

#include "check.hpp"
#include "synwave/processor_settings.hpp"

#ifndef SYNWAVE_ENCODER_EXAMPLES
#error "SYNWAVE_ENCODER_EXAMPLES must name docs/examples"
#endif

int main() {
    using namespace synwave::encoder;
    const std::string examples = SYNWAVE_ENCODER_EXAMPLES;

    CHECK(validate(ProcessorPreset()).empty());
    CHECK(validate(ProcessorStation()).empty());

    for (const char* name : {"neutral", "voice", "music", "talk-music"}) {
        ProcessorPreset preset;
        const std::string content = synwave::test::read_file((examples + "/presets/" + name + ".preset").c_str());
        CHECK(parse_preset(content, preset).empty());
        CHECK(preset.name == name && preset.version == 1);
    }

    const std::string neutral = synwave::test::read_file((examples + "/presets/neutral.preset").c_str());
    ProcessorPreset from_file;
    CHECK(parse_preset(neutral, from_file).empty());
    const ProcessorPreset defaults;
    CHECK(from_file.ratio == defaults.ratio && from_file.release_ms == defaults.release_ms && from_file.threshold_db == defaults.threshold_db);

    // A damaged preset, or one of another format, is refused and the one in use stays.
    ProcessorPreset kept;
    kept.name = "in use";
    const auto refused = [&kept](const std::string& content) { return !parse_preset(content, kept).empty() && kept.name == "in use"; };
    const auto with = [&neutral](const std::string& from, const std::string& to) {
        std::string copy = neutral;
        copy.replace(copy.find(from), from.size(), to);
        return copy;
    };
    CHECK(refused(""));
    CHECK(refused(neutral.substr(0, neutral.size() / 2)));
    CHECK(refused(neutral.substr(0, neutral.rfind("drive_db"))));
    CHECK(refused(with("preset_format = 1", "preset_format = 2")));
    CHECK(refused(with("preset_format = 1", "")));
    CHECK(refused(neutral + "ratio = 3\n"));
    CHECK(refused(neutral + "mystery = 1\n"));
    CHECK(refused(with("ratio = 3", "ratio = 30")));
    CHECK(refused(with("ratio = 3", "ratio = nan")));
    CHECK(refused(with("ratio = 3", "ratio 3")));
    CHECK(refused(with("120, 500, 2000, 6000", "120, 500, 2000")));
    CHECK(refused(with("120, 500, 2000, 6000", "120, 500, 2000, 6000, 9000")));
    CHECK(refused(with("120, 500, 2000, 6000", "300, 500, 2000, 6000")));
    CHECK(refused(with("low_cut_hz = 30", "low_cut_hz = 10")));
    CHECK(refused(with("agc_gate_dbfs = -45", "agc_gate_dbfs = -20")));

    ProcessorPreset bad;
    bad.drive_db = std::numeric_limits<double>::quiet_NaN();
    CHECK(!validate(bad).empty());

    // The switches and the band AGC may be left out; left out, the sound is what it was.
    CHECK(from_file.multiband_compressor && from_file.band_limiters && !from_file.band_agc);
    ProcessorPreset switched;
    CHECK(parse_preset(neutral + "multiband_compressor = off\nband_limiters = off\nband_agc = on\n"
                                 "band_agc_target_dbfs = -30, -28, -26, -24, -22\nband_agc_up_db_per_s = 1\n"
                                 "band_agc_down_db_per_s = 4\nband_agc_range_db = 9\nband_agc_gate_dbfs = -55\n",
                       switched)
              .empty());
    CHECK(!switched.multiband_compressor && !switched.band_limiters && switched.band_agc && switched.band_agc_target_dbfs[4] == -22.0 &&
          switched.band_agc_range_db == 9.0 && switched.band_agc_gate_dbfs == -55.0);
    CHECK(refused(neutral + "band_agc = on\nband_agc = off\n"));
    CHECK(refused(neutral + "band_agc = maybe\n"));
    CHECK(refused(neutral + "band_agc_range_db = 30\n"));
    CHECK(refused(neutral + "band_agc_target_dbfs = -24\n"));
    CHECK(refused(neutral + "band_agc_gate_dbfs = -10\n"));
    CHECK(refused(with("ratio = 3", "band_agc = on")));  // an optional key does not stand in for a required one

    ProcessorStation station;
    CHECK(parse_station(synwave::test::read_file((examples + "/processor.conf").c_str()), station).empty());
    CHECK(station.preemphasis_us == 50.0 && station.ceiling == 1.0 && station.cpu_recover_s == 60.0);
    CHECK(parse_station("preemphasis_us = 75\n", station).empty() && station.preemphasis_us == 75.0);
    CHECK(!parse_station("ceiling = 1.2\n", station).empty() && station.ceiling == 1.0);
    CHECK(!parse_station("preemphasis_us = 60\n", station).empty());
    CHECK(!parse_station("band_lookahead_ms = 6\n", station).empty());
    CHECK(!parse_station("cpu_low = 0.95\n", station).empty());
    CHECK(parse_station("mystery = 1\n", station) == "line 1: unknown key mystery");
    return 0;
}
