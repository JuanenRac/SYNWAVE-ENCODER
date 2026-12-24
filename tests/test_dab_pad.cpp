// =============================================================================
// SYNWAVE - tests/test_dab_pad.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "check.hpp"
#include "synwave/dab_pad.hpp"

using namespace synwave::encoder;
using Bytes = std::vector<std::uint8_t>;

namespace {

// A receiver for these tests: it takes PAD fields one by one and collects the X-PAD data groups. The length of a group comes
// from its own prefix, and a group is kept only if its CRC is right.
struct Receiver {
    std::vector<Bytes> groups;
    Bytes current;
    bool broken = false;

    void take(const Bytes& pad_field) {
        if (pad_field.size() < 6) {
            broken = true;
            return;
        }
        const std::uint8_t indicator = pad_field[pad_field.size() - 2] & 0x30;
        const bool has_ci = (pad_field.back() & 0x02) != 0;
        Bytes xpad(pad_field.begin(), pad_field.end() - 2);
        std::reverse(xpad.begin(), xpad.end());
        std::size_t data_at = 0;
        if (has_ci) {
            const unsigned application = xpad[0] & 0x1F;
            broken = broken || (application != 2 && application != 3);
            if (application == 2) {
                current.clear();
            }
            data_at = indicator == 0x10 ? 1 : 2;
            if (indicator == 0x20) {
                const std::size_t sizes[] = {4, 6, 8, 12, 16, 24, 32, 48};
                broken = broken || xpad[1] != 0 || xpad.size() != 2 + sizes[xpad[0] >> 5];
            }
        }
        current.insert(current.end(), xpad.begin() + static_cast<std::ptrdiff_t>(data_at), xpad.end());
        if (current.size() < 2) {
            return;
        }
        const bool command = (current[0] & 0x10) != 0;
        std::size_t length = 4;
        if (!command) {
            length += (current[0] & 0x0FU) + 1;
        } else if ((current[0] & 0x0F) == 2) {
            length += (current[1] & 0x0FU) + 1;
        }
        if (current.size() >= length) {
            const std::uint16_t crc = dabplus::au_crc(current.data(), length - 2);
            if (current[length - 2] == (crc >> 8) && current[length - 1] == (crc & 0xFF)) {
                groups.emplace_back(current.begin(), current.begin() + static_cast<std::ptrdiff_t>(length - 2));
            } else {
                broken = true;
            }
            current.clear();
        }
    }
};

// The next `count` data groups an inserter sends.
std::vector<Bytes> receive(pad::Inserter& inserter, std::size_t count) {
    Receiver receiver;
    for (int i = 0; i < 2000 && receiver.groups.size() < count; ++i) {
        receiver.take(inserter.next_pad_field());
    }
    if (receiver.broken || receiver.groups.size() < count) {
        receiver.groups.clear();
    }
    receiver.groups.resize(count);
    return receiver.groups;
}

std::string label_of(const std::vector<Bytes>& groups) {
    std::string text;
    for (const Bytes& g : groups) {
        if (g.size() > 2 && (g[0] & 0x10) == 0) {
            text.append(g.begin() + 2, g.end());
        }
    }
    return text;
}

int crc_known_value() {
    // Published check value of this CRC (x16 + x12 + x5 + 1, all ones at the start, result inverted).
    const std::string digits = "123456789";
    CHECK(dabplus::au_crc(reinterpret_cast<const std::uint8_t*>(digits.data()), digits.size()) == 0xD64E);
    return 0;
}

int exact_fields() {
    pad::Inserter inserter;
    CHECK(inserter.next_pad_field().empty());
    CHECK(inserter.configure({pad::XPad::Short, 0, pad::Charset::EbuLatin, false}).empty());
    CHECK(inserter.set_message({"Hi", {}, false, false}).empty());
    // one and only segment of 2 characters, EBU Latin
    const std::uint8_t body[] = {0x61, 0x00, 'H', 'i'};
    const std::uint16_t crc = dabplus::au_crc(body, sizeof body);
    const auto high = static_cast<std::uint8_t>(crc >> 8);
    const auto low = static_cast<std::uint8_t>(crc & 0xFF);
    // short X-PAD: contents indicator and 3 bytes, sent in reverse order, then F-PAD
    CHECK(inserter.next_pad_field() == (Bytes{'H', 0x00, 0x61, 0x02, 0x10, 0x02}));
    CHECK(inserter.next_pad_field() == (Bytes{0x00, low, high, 'i', 0x10, 0x00}));
    CHECK(inserter.next_pad_field() == (Bytes{'H', 0x00, 0x61, 0x02, 0x10, 0x02}));  // repeated

    CHECK(inserter.configure({pad::XPad::Variable, 8, pad::Charset::EbuLatin, false}).empty());
    CHECK(inserter.next_pad_field().empty());  // new settings forget the label
    CHECK(inserter.set_message({"Hi", {}, false, false}).empty());
    const Bytes field = inserter.next_pad_field();
    // the toggle bit is inverted because the earlier label was taken off
    CHECK(field.size() == 12 && field[10] == 0x20 && field[11] == 0x02);
    CHECK(field[9] == ((2 << 5) | 2) && field[8] == 0 && field[7] == 0xE1 && field[5] == 'H' && field[4] == 'i');
    return 0;
}

int labels_and_segments() {
    const std::string long_text = "0123456789abcdefghijklmnopqrstuvwxyz";
    for (const pad::XPad xpad : {pad::XPad::Short, pad::XPad::Variable}) {
        for (const unsigned size : {4U, 6U, 8U, 12U, 16U, 24U, 32U, 48U}) {
            pad::Inserter inserter;
            CHECK(inserter.configure({xpad, size, pad::Charset::Utf8, false}).empty());
            CHECK(inserter.set_message({long_text, {}, false, false}).empty());
            const std::vector<Bytes> groups = receive(inserter, 3);
            CHECK(label_of(groups) == long_text);
            CHECK(groups[0][0] == 0x4F && groups[0][1] == 0xF0);  // first, 16 characters, UTF-8
            CHECK(groups[1][0] == 0x0F && groups[1][1] == 0x10);  // second segment
            CHECK(groups[2][0] == 0x23 && groups[2][1] == 0x20);  // last, 4 characters
        }
    }
    pad::Inserter inserter;
    CHECK(inserter.set_message({std::string(128, 'x'), {}, false, false}).empty());
    const std::vector<Bytes> eight = receive(inserter, 8);
    CHECK(eight[7][0] == 0x2F && eight[7][1] == 0x70 && label_of(eight).size() == 128);
    return 0;
}

int toggle_and_changes() {
    pad::Inserter inserter;
    CHECK(inserter.set_message({"first", {}, false, false}).empty());
    CHECK((receive(inserter, 1)[0][0] & 0x80) == 0);
    inserter.next_pad_field();
    CHECK(inserter.set_message({"second label, longer than one segment", {}, false, false}).empty());
    std::vector<Bytes> groups = receive(inserter, 3);
    CHECK((groups[0][0] & 0xC0) == 0xC0 && label_of(groups) == "second label, longer than one segment");
    // the same label again changes nothing: the next group goes on where the label was
    inserter.next_pad_field();
    pad::Inserter twin = inserter;
    CHECK(inserter.set_message({"second label, longer than one segment", {}, false, false}).empty());
    CHECK(inserter.next_pad_field() == twin.next_pad_field());
    CHECK(inserter.set_message({"third", {}, false, false}).empty());
    CHECK((receive(inserter, 1)[0][0] & 0x80) == 0);

    inserter.clear_display();
    groups = receive(inserter, 2);
    CHECK(groups[0] == (Bytes{0x71, 0x00}) && groups[1] == groups[0]);
    CHECK(inserter.set_message({"third", {}, false, false}).empty());
    CHECK((receive(inserter, 1)[0][0] & 0x80) != 0);  // shown again, so it counts as a new label
    inserter.clear_display();
    CHECK(receive(inserter, 1)[0] == (Bytes{0xF1, 0x00}));  // a label was shown in between: another command
    inserter.clear_display();
    CHECK(receive(inserter, 1)[0] == (Bytes{0xF1, 0x00}));  // the same command: its toggle stays
    inserter.stop();
    CHECK(inserter.next_pad_field().empty());
    return 0;
}

int dl_plus() {
    pad::Inserter inserter;
    CHECK(inserter.configure({pad::XPad::Variable, 16, pad::Charset::Utf8, true}).empty());
    // "Zoë - Año": positions count characters, not bytes
    const std::string text = "Zo\xC3\xAB - A\xC3\xB1o";
    pad::Message message{text, {{pad::kItemArtistType, 0, 2}, {pad::kItemTitleType, 6, 2}}, true, true};
    CHECK(inserter.set_message(message).empty());
    std::vector<Bytes> groups = receive(inserter, 3);
    CHECK(label_of({groups[0]}) == text);
    // whole label first, then the command: one segment, link bit as the label toggle, IT, IR and two tags
    CHECK(groups[1] == (Bytes{0x72, 0x06, 0x0D, 4, 0, 2, 1, 6, 2}));
    CHECK(groups[2] == groups[0]);

    message.item_running = false;  // only the command changes
    CHECK(inserter.set_message(message).empty());
    groups = receive(inserter, 2);
    CHECK((groups[0][0] & 0x80) == 0 && groups[1][0] == 0xF2 && groups[1][2] == 0x09);

    message.text = "Another";
    message.tags.clear();  // no tags: the dummy one
    CHECK(inserter.set_message(message).empty());
    groups = receive(inserter, 2);
    CHECK((groups[0][0] & 0x80) != 0 && groups[1] == (Bytes{0x72, 0x83, 0x08, 0, 0, 0}));
    return 0;
}

int refusals() {
    pad::Inserter inserter;
    std::size_t n = 0;
    CHECK(!pad::validate_text("", pad::Charset::Utf8, n).empty());
    CHECK(!pad::validate_text(std::string(129, 'x'), pad::Charset::Utf8, n).empty());
    for (const char* bad : {"\xC3", "\xC0\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\x80", "a\tb", "a\x7F", "\xC2\x85"}) {
        CHECK(!pad::validate_text(bad, pad::Charset::Utf8, n).empty());
    }
    for (const char* bad : {"\\", "^", "`", "{", "\xE6\xBC\xA2"}) {  // not in EBU Latin
        CHECK(!pad::validate_text(bad, pad::Charset::EbuLatin, n).empty());
    }
    // EBU Latin has its own codes: 0x24 is not the dollar sign, and accented letters take one byte each.
    CHECK(pad::validate_text("$5 \xC3\xB1 \xE2\x82\xAC", pad::Charset::EbuLatin, n).empty() && n == 6);
    CHECK(pad::encode_label("A$\xC3\xB1\xC3\xA9\xE2\x82\xAC", pad::Charset::EbuLatin) == "A\xAB\x9A\x82\xA9");
    CHECK(pad::encode_label("\xC3\xA9", pad::Charset::Utf8) == "\xC3\xA9");
    CHECK(pad::to_ebu_repertoire("Rock \xE2\x80\x99n\xE2\x80\x99 {roll} \xE6\xBC\xA2") == "Rock 'n' (roll) ?");
    std::string accents;
    for (int i = 0; i < 128; ++i) {
        accents += "\xC3\xA9";
    }
    CHECK(pad::validate_text(accents, pad::Charset::EbuLatin, n).empty() && n == 128);
    CHECK(!pad::validate_text(accents + "e", pad::Charset::EbuLatin, n).empty());
    CHECK(pad::validate_text("News\x0B and\x1F more\x0A text", pad::Charset::EbuLatin, n).empty() && n == 21);
    CHECK(!pad::validate_text("12345678901234567\x0B", pad::Charset::Utf8, n).empty());
    CHECK(pad::validate_text("1234567890123456\x0A" "1234567890123456\x0B", pad::Charset::Utf8, n).empty());
    CHECK(!pad::validate_text("a\x0A" "b\x0A" "c\x0B", pad::Charset::Utf8, n).empty());
    CHECK(!pad::validate_text("a\x0B" "b\x0B", pad::Charset::Utf8, n).empty());

    CHECK(!pad::validate({pad::XPad::Variable, 5, pad::Charset::Utf8, false}).empty());
    CHECK(!inserter.set_message({"abc", {{1, 0, 2}}, false, false}).empty());  // DL Plus off
    CHECK(inserter.configure({pad::XPad::Variable, 16, pad::Charset::Utf8, true}).empty());
    CHECK(!inserter.configure({pad::XPad::Variable, 7, pad::Charset::Utf8, true}).empty());
    CHECK(inserter.set_message({"abc", {{1, 0, 2}}, false, false}).empty());
    const pad::Inserter before = inserter;
    for (const pad::Tag tag : {pad::Tag{1, 0, 3}, pad::Tag{1, 3, 0}, pad::Tag{24, 0, 0}, pad::Tag{54, 0, 0}, pad::Tag{64, 0, 0},
                               pad::Tag{0, 1, 0}, pad::Tag{59, 0, 0}}) {
        CHECK(!inserter.set_message({"abc", {tag}, false, false}).empty());
    }
    CHECK(!inserter.set_message({"abc", std::vector<pad::Tag>(5, pad::Tag{1, 0, 0}), false, false}).empty());
    CHECK(inserter.set_message({"abc", {{20, 0, 2}, {59, 1, 0}}, false, false}).empty());
    pad::Inserter untouched = before;
    CHECK(receive(untouched, 2)[1][3] == 1);
    return 0;
}

int access_unit() {
    pad::Inserter inserter;
    CHECK(inserter.set_message({"On air", {}, false, false}).empty());
    const Bytes field = inserter.next_pad_field();
    const Bytes element = pad::data_stream_element(field, 1);
    CHECK(element.size() == field.size() + 2 && element[0] == 0x82 && element[1] == field.size());
    CHECK(std::equal(field.begin(), field.end(), element.begin() + 2));
    CHECK(pad::data_stream_element({}).empty() && pad::data_stream_element(field, 16).empty());
    CHECK(pad::data_stream_element(Bytes(255, 0)).empty());

    // the element at the start of each access unit, inside a DAB+ super frame
    const dabplus::AudioParams params;
    const std::size_t each = dabplus::au_payload_bytes(params, 64) / 3;
    std::vector<AccessUnit> aus(3);
    for (AccessUnit& au : aus) {
        au.bytes = pad::data_stream_element(inserter.next_pad_field());
        au.bytes.resize(each, 0x5A);
    }
    aus.back().bytes.resize(dabplus::au_payload_bytes(params, 64) - 2 * each, 0x5A);
    Bytes frame;
    CHECK(dabplus::build_super_frame(params, 64, aus, frame).empty());
    dabplus::SuperFrame read;
    CHECK(dabplus::read_super_frame(frame, 64, read).empty());
    CHECK(read.aus[0].bytes[0] == 0x80 && read.aus[0].bytes == aus[0].bytes);
    return 0;
}

int configuration_text() {
    pad::PadSettings settings;
    pad::Message message;
    CHECK(pad::parse_pad(synwave::test::read_file(SYNWAVE_ENCODER_EXAMPLE_PAD), settings, message).empty());
    CHECK(settings.dl_plus && settings.subfield_bytes == 16 && message.tags.size() == 2 && message.item_running);
    CHECK(message.text.substr(message.tags[0].start, message.tags[0].length + 1) == "Example Artist");
    CHECK(message.text.substr(message.tags[1].start, message.tags[1].length + 1) == "Example Title");
    CHECK(pad::parse_pad("xpad = short\ncharset = ebu\ntext = a = b\n", settings, message).empty());
    CHECK(settings.xpad == pad::XPad::Short && message.text == "a = b" && message.tags.empty());
    for (const char* bad : {"xpad = long\ntext = a", "tag = 1 0\ntext = a", "tag = 1 0 0 0\ntext = a", "nothing = 1", "text",
                            "subfield_bytes = 10\ntext = a", "dl_plus = true\ntag = 1 0 5\ntext = a", "xpad = short"}) {
        CHECK(!pad::parse_pad(bad, settings, message).empty());
    }
    CHECK(message.text == "a = b");  // unchanged by the refused texts
    return 0;
}

// Known answer, computed apart from the code under test: the label "Hi" in one variable size X-PAD sub-field of 8 bytes.
int known_field() {
    pad::Inserter inserter;
    pad::PadSettings settings;
    settings.subfield_bytes = 8;
    CHECK(inserter.configure(settings).empty());
    CHECK(inserter.set_message({"Hi", {}, false, false}).empty());
    CHECK((inserter.next_pad_field() == Bytes{0x00, 0x00, 0xE1, 0xCE, 0x69, 0x48, 0xF0, 0x61, 0x00, 0x42, 0x20, 0x02}));
    return 0;
}

}  // namespace

int main() {
    if (known_field() != 0) {
        return 1;
    }
    for (int (*test)() : {crc_known_value, exact_fields, labels_and_segments, toggle_and_changes, dl_plus, refusals, access_unit,
                          configuration_text}) {
        if (test() != 0) {
            return 1;
        }
    }
    return 0;
}
