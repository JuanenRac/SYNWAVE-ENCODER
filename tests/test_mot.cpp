// =============================================================================
// SYNWAVE - tests/test_mot.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "synwave/mot.hpp"

#include "check.hpp"

using namespace synwave::encoder;
using Bytes = std::vector<std::uint8_t>;

namespace {

bool crc_ok(const Bytes& group) {
    const std::uint16_t crc = dabplus::au_crc(group.data(), group.size() - 2);
    return group[group.size() - 2] == (crc >> 8) && group.back() == (crc & 0xFF);
}

}  // namespace

int main() {
    Bytes image = {0xFF, 0xD8, 0xFF, 0xE0};
    for (int i = 0; i < 1500; ++i) {
        image.push_back(static_cast<std::uint8_t>(i * 7));
    }
    pad::MotEncoder mot(512);
    CHECK(mot.encode({1, 2, 3, 4}, "a.jpg", 1).empty());
    CHECK(mot.encode(image, "", 1).empty());
    Bytes large(pad::kSlideMaxBytes + 1, 0xFF);
    large[1] = 0xD8;
    CHECK(mot.encode(large, "a.jpg", 1).empty());

    // Known answer, computed apart from the code under test: the length indicator and the header data group of a picture of
    // four bytes named a.jpg with transport id 0x0102.
    const auto known = pad::MotEncoder().encode({0xFF, 0xD8, 0xFF, 0xE0}, "a.jpg", 0x0102);
    CHECK(known.size() == 4);
    CHECK((known[0].bytes == Bytes{0x00, 0x1F, 0x01, 0x2E}));
    CHECK((known[1].bytes == Bytes{0x73, 0x00, 0x80, 0x00, 0x12, 0x01, 0x02, 0x00, 0x14, 0x00, 0x00, 0x00, 0x40, 0x0A, 0x04, 0x01,
                                   0x85, 0x00, 0x00, 0x00, 0x00, 0xCC, 0x06, 0x40, 0x61, 0x2E, 0x6A, 0x70, 0x67, 0xDE, 0x55}));

    // Category and links: the header data group carries each as a parameter of variable length.
    pad::SlideInfo info{2, 7, "News", "http://x.example/a", std::string(200, 'u')};
    CHECK(pad::validate(info).empty());
    const auto with = pad::MotEncoder().encode({0xFF, 0xD8, 0xFF, 0xE0}, "a.jpg", 1, info);
    CHECK(with.size() == 4 && crc_ok(with[1].bytes));
    const std::string header(with[1].bytes.begin(), with[1].bytes.end());
    CHECK(header.find(std::string("\xE5\x02\x02\x07", 4)) != std::string::npos);
    CHECK(header.find(std::string("\xE6\x04News", 6)) != std::string::npos);
    CHECK(header.find(std::string("\xE7\x12http://x.example/a", 20)) != std::string::npos);
    CHECK(header.find(std::string("\xE8\x80\xC8uuu", 6)) != std::string::npos);
    CHECK(!pad::validate(pad::SlideInfo{1, 0, "", "", ""}).empty());
    CHECK(!pad::validate(pad::SlideInfo{0, 0, "T", "", ""}).empty());
    CHECK(!pad::validate(pad::SlideInfo{0, 0, "", "with blank", ""}).empty());
    CHECK(mot.encode(image, "a.jpg", 1, pad::SlideInfo{300, 1, "", "", ""}).empty());

    pad::PadSchedule schedule;
    pad::PadSettings settings;
    settings.subfield_bytes = 48;
    CHECK(schedule.configure(settings).empty());
    CHECK(schedule.label().set_message({"A label", {}, false, false}).empty());
    CHECK(schedule.queue(mot.encode(image, "cover.jpg", 0x1234)));

    // Read the PAD fields back as a receiver would: the contents indicator gives the application and the length.
    std::map<unsigned, Bytes> open;
    std::vector<Bytes> groups;
    std::size_t expected = 0;
    std::size_t labels = 0;
    for (int i = 0; i < 2000 && schedule.pending_groups() != 0; ++i) {
        Bytes field = schedule.next_pad_field();
        CHECK(field.size() > 4 && field.back() == 0x02 && field[field.size() - 2] == 0x20);
        field.resize(field.size() - 2);
        std::reverse(field.begin(), field.end());
        constexpr unsigned sizes[] = {4, 6, 8, 12, 16, 24, 32, 48};
        const unsigned application = field[0] & 0x1FU;
        const unsigned size = sizes[field[0] >> 5];
        CHECK(field[1] == 0 && field.size() == 2 + size);
        const Bytes data(field.begin() + 2, field.end());
        if (application == 1) {
            CHECK(size == 4 && crc_ok(data));
            expected = (static_cast<std::size_t>(data[0] & 0x3F) << 8) | data[1];
        } else if (application == 12 || application == 13) {
            Bytes& group = open[12];
            if (application == 12) {
                group.clear();
            }
            group.insert(group.end(), data.begin(), data.end());
            if (expected != 0 && group.size() >= expected) {
                group.resize(expected);
                CHECK(crc_ok(group));
                groups.push_back(group);
                expected = 0;
            }
        } else {
            CHECK(application == 2 || application == 3);
            ++labels;
        }
    }
    CHECK(schedule.pending_groups() == 0 && labels > 0);
    CHECK(groups.size() == 1 + 3);  // the header and three segments of the body
    CHECK((groups[0][0] & 0x0F) == 3 && (groups[1][0] & 0x0F) == 4);
    CHECK(groups[0][5] == 0x12 && groups[0][6] == 0x34);
    const Bytes head(groups[0].begin() + 9, groups[0].end() - 2);
    std::uint64_t core = 0;
    for (int i = 0; i < 7; ++i) {
        core = (core << 8) | head[static_cast<std::size_t>(i)];
    }
    CHECK((core >> 28) == image.size() && ((core >> 15) & 0x1FFF) == head.size() && ((core >> 9) & 0x3F) == 2 && (core & 0x1FF) == 1);
    Bytes body;
    for (std::size_t g = 1; g < groups.size(); ++g) {
        CHECK((groups[g][2] & 0x80) == (g + 1 == groups.size() ? 0x80 : 0));
        body.insert(body.end(), groups[g].begin() + 9, groups[g].end() - 2);
    }
    CHECK(body == image);

    // Several sub-fields a field: the same sequence of sub-fields as one a field, so the same data groups come out, in fewer
    // fields. The list of contents indicators ends with a zero when it has fewer than four.
    for (unsigned subfields = 2; subfields <= pad::kMaxSubfields; ++subfields) {
        pad::PadSettings several = settings;
        several.subfields = subfields;
        pad::PadSchedule one;
        pad::PadSchedule many;
        CHECK(one.configure(settings).empty() && many.configure(several).empty());
        CHECK(one.label().set_message({"A label longer than one segment of the label", {}, false, false}).empty());
        CHECK(many.label().set_message({"A label longer than one segment of the label", {}, false, false}).empty());
        pad::MotEncoder first;
        pad::MotEncoder second;
        CHECK(one.queue(first.encode(image, "cover.jpg", 9)) && many.queue(second.encode(image, "cover.jpg", 9)));
        const auto read = [](pad::PadSchedule& from, std::size_t& fields, std::size_t largest) {
            std::vector<std::pair<unsigned, Bytes>> out;
            constexpr unsigned sizes[] = {4, 6, 8, 12, 16, 24, 32, 48};
            fields = 0;
            while (from.pending_groups() != 0 && fields < 2000) {
                Bytes field = from.next_pad_field();
                ++fields;
                if (field.size() < 4 || field.size() > largest || field.back() != 0x02) {
                    return std::vector<std::pair<unsigned, Bytes>>{};
                }
                field.resize(field.size() - 2);
                std::reverse(field.begin(), field.end());
                std::vector<unsigned> list;
                std::size_t at = 0;
                while (list.size() < 4 && field[at] != 0) {
                    list.push_back(field[at++]);
                }
                at += list.size() < 4 ? 1 : 0;
                for (const unsigned indicator : list) {
                    const unsigned size = sizes[indicator >> 5];
                    out.push_back({indicator & 0x1FU, Bytes(field.begin() + static_cast<std::ptrdiff_t>(at),
                                                            field.begin() + static_cast<std::ptrdiff_t>(at + size))});
                    at += size;
                }
                if (at != field.size()) {
                    return std::vector<std::pair<unsigned, Bytes>>{};
                }
            }
            return out;
        };
        std::size_t one_fields = 0;
        std::size_t many_fields = 0;
        const auto expected_parts = read(one, one_fields, pad::largest_pad_field(settings, 1));
        const auto got = read(many, many_fields, pad::largest_pad_field(several, subfields));
        CHECK(!expected_parts.empty() && got.size() >= expected_parts.size());
        CHECK(std::equal(expected_parts.begin(), expected_parts.end(), got.begin()));
        CHECK(many_fields * 3 < one_fields * 2);
    }
    pad::PadSettings wrong = settings;
    wrong.subfields = 5;
    CHECK(!pad::validate(wrong).empty());
    wrong.subfields = 2;
    wrong.xpad = pad::XPad::Short;
    CHECK(!pad::validate(wrong).empty());
    CHECK(pad::largest_pad_field(settings, 4) == 4 * 48 + 4 + 2);

    pad::PadSettings shorter;
    shorter.xpad = pad::XPad::Short;
    CHECK(schedule.configure(shorter).empty());
    CHECK(!schedule.queue(mot.encode(image, "cover.jpg", 1)));
    return 0;
}
