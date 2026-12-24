// =============================================================================
// SYNWAVE - tests/test_pad_source.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "synwave/pad_source.hpp"

#include "check.hpp"

using namespace synwave::encoder;
using Bytes = std::vector<std::uint8_t>;

int main() {
    pad::NowPlaying now;
    CHECK(pad::parse_now_playing("artist = A\ntitle = B\n", now).empty());
    CHECK(now.artist == "A" && now.title == "B");
    CHECK(pad::parse_now_playing("StreamTitle='Some One - It's so';StreamUrl='';", now).empty());
    CHECK(now.artist == "Some One" && now.title == "It's so");
    CHECK(pad::parse_now_playing("\xEF\xBB\xBF# comment\nOnly a name of a programme\n", now).empty());
    CHECK(now.artist.empty() && now.text == "Only a name of a programme");
    CHECK(pad::parse_now_playing("Jos\xE9 - Caf\xE9\r\n", now).empty());  // ISO Latin 1
    CHECK(now.artist == "Jos\xC3\xA9" && now.title == "Caf\xC3\xA9");
    CHECK(!pad::parse_now_playing("", now).empty());
    CHECK(!pad::parse_now_playing("one\ntwo\n", now).empty());
    CHECK(!pad::parse_now_playing("artist = A\nalbum = C\n", now).empty());
    CHECK(!pad::parse_now_playing("StreamTitle='", now).empty());
    CHECK(!pad::parse_now_playing("StreamTitle='';", now).empty());
    CHECK(now.title == "Caf\xC3\xA9");  // unchanged by a refusal

    pad::Message message = pad::message_of(now, true);
    CHECK(message.text == "Jos\xC3\xA9 - Caf\xC3\xA9" && message.item_running);
    CHECK(message.tags.size() == 2);
    CHECK(message.tags[0].content_type == 4 && message.tags[0].start == 0 && message.tags[0].length == 3);
    CHECK(message.tags[1].content_type == 1 && message.tags[1].start == 7 && message.tags[1].length == 3);
    CHECK(pad::message_of(now, false).tags.empty());

    std::string accents;
    for (int i = 0; i < 100; ++i) {
        accents += "\xC3\xA9";
    }
    message = pad::message_of({accents, "B", ""}, true);
    CHECK(message.text.size() == 128);
    CHECK(message.tags.size() == 1 && message.tags[0].length == 63);
    pad::PadSettings settings;
    settings.dl_plus = true;
    pad::PadSchedule schedule;
    CHECK(schedule.configure(settings).empty());
    CHECK(schedule.label().set_message(message).empty());

    // Pictures of a folder.
    const std::filesystem::path folder = "pad_source_pictures";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directory(folder);
    std::size_t pictures = 0;
    CHECK(!pad::queue_pictures(folder, schedule, pictures).empty());
    CHECK(!pad::queue_pictures(folder / "none", schedule, pictures).empty());
    const char jpeg[] = {'\xFF', '\xD8', '\xFF', '\xE0', 1, 2, 3, 4};
    std::ofstream(folder / "b.JPG", std::ios::binary).write(jpeg, sizeof(jpeg));
    std::ofstream(folder / "a.jpg", std::ios::binary).write(jpeg, sizeof(jpeg));
    CHECK(pad::queue_pictures(folder, schedule, pictures).empty());
    CHECK(pictures == 2 && schedule.pending_groups() == 8);
    std::ofstream(folder / "c.png", std::ios::binary) << "not a picture";
    CHECK(!pad::queue_pictures(folder, schedule, pictures).empty());
    CHECK(schedule.pending_groups() == 8);

    // Silent super frames: every access unit starts with its PAD and is silence after it.
    dabplus::AudioParams params;
    params.sbr = false;
    CHECK(schedule.configure(settings).empty());
    CHECK(schedule.label().set_message(pad::message_of({"A", "B", ""}, true)).empty());
    Bytes stream;
    CHECK(pad::silent_super_frames(params, 64, 3, &schedule, settings, stream).empty());
    std::vector<AccessUnit> units;
    CHECK(dabplus::unpack_units(stream, 64, units).empty());
    CHECK(units.size() == 3 * 6);
    for (const AccessUnit& unit : units) {
        CHECK(unit.bytes[0] == 0x80 && unit.bytes[1] == 20);  // 16 byte sub-field, 2 of its list and F-PAD
        const Bytes rest(unit.bytes.begin() + 22, unit.bytes.end());
        CHECK(rest == aac::silent_access_unit(true, rest.size()));
    }
    CHECK(pad::silent_super_frames(params, 64, 1, nullptr, settings, stream).empty());
    CHECK(!pad::silent_super_frames(params, 8, 1, &schedule, settings, stream).empty());

    // Coded units with room: the PAD goes first and the unit follows unchanged.
    const std::vector<AccessUnit> coded = dabplus::test_units(params, 64, 2, 30);
    CHECK(coded.size() == 12);
    CHECK(pad::pack_units_with_pad(params, 64, coded, schedule, settings, stream).empty());
    CHECK(dabplus::unpack_units(stream, 64, units).empty());
    for (std::size_t i = 0; i < units.size(); ++i) {
        const Bytes& unit = units[i].bytes;
        CHECK(unit[0] == 0x80 && unit.size() == coded[i].bytes.size() + 30);
        CHECK(std::equal(coded[i].bytes.begin(), coded[i].bytes.end(), unit.begin() + 30));
    }
    const Bytes before = stream;
    CHECK(!pad::pack_units_with_pad(params, 64, dabplus::test_units(params, 64, 1, 21), schedule, settings, stream).empty());
    CHECK(!pad::pack_units_with_pad(params, 64, dabplus::test_units(params, 64, 1), schedule, settings, stream).empty());
    CHECK(!pad::pack_units_with_pad(params, 64, {}, schedule, settings, stream).empty());
    CHECK(stream == before);
    CHECK(dabplus::test_units(params, 64, 1, 4096).empty());
    std::filesystem::remove_all(folder);
    return 0;
}
