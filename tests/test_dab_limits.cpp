// =============================================================================
// SYNWAVE - tests/test_dab_limits.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Boundary and failure cases of the DAB+ data model that the main test does not cover: exact label and identifier limits, the
// order and wording of the checks, the capacity edge with the smallest and the largest sub-channels, and the sectioned text
// (numbers, sections, line numbers and the all-or-nothing rule). No DAB+ coding is involved.
#include "synwave/dab_model.hpp"

#include <string>

#include "check.hpp"

namespace {

namespace dab = synwave::encoder::dab;

dab::Ensemble sample() {
    dab::Ensemble e;
    e.eid = 0xC123;
    e.label = "SYNWAVE LAB";
    e.short_label = "SYNWAVE";
    dab::Service service;
    service.sid = 0xC201;
    service.label = "Lab One";
    service.short_label = "LabOne";
    dab::Component component;
    component.subchannel_id = 1;
    component.bitrate_kbps = 72;
    service.components.push_back(component);
    e.services.push_back(service);
    return e;
}

// The smallest text that parses: one ensemble, one service, one component.
const char* const kBase =
    "[ensemble]\neid = C123\nlabel = LAB\n"
    "[service]\nsid = C201\nlabel = SVC\npty = 0\n"
    "[component]\nsubchannel = 1\nbitrate_kbps = 72\nprotection = 3A\nsample_rate_hz = 48000\n";

// kBase with one line replaced (by the text of the key up to '=') or an extra line added at the end.
std::string with_line(const std::string& key, const std::string& value) {
    std::string text = kBase;
    const std::string wanted = "\n" + key + " = ";
    const std::size_t at = text.find(wanted);
    if (at == std::string::npos) {
        return text + key + " = " + value + "\n";
    }
    const std::size_t end = text.find('\n', at + 1);
    return text.replace(at, end - at, wanted + value);
}

}  // namespace

int main() {
    // ---- Capacity arithmetic at the extremes -----------------------------------------------------------------------------
    CHECK(dab::capacity_units(8, dab::Protection::P4A) == 4);
    CHECK(dab::capacity_units(192, dab::Protection::P1A) == 288);
    CHECK(dab::capacity_units(192, dab::Protection::P4A) == 96);
    CHECK(dab::capacity_units(8, dab::Protection::P1A) == 12);
    CHECK(dab::capacity_units(0, dab::Protection::P3A) == 0);

    // ---- Short labels: repeated characters and edges ---------------------------------------------------------------------
    CHECK(dab::is_short_label_of("AAB", "AA"));
    CHECK(!dab::is_short_label_of("AAB", "AAA"));
    CHECK(dab::is_short_label_of("AAB", "AB"));
    CHECK(!dab::is_short_label_of("AAB", "BA"));
    CHECK(!dab::is_short_label_of("", "A"));
    CHECK(dab::is_short_label_of("", ""));
    CHECK(dab::is_short_label_of("Radio One", "RadioOne"));
    CHECK(!dab::is_short_label_of("Radio One", "radio"));  // case matters

    // ---- Labels: exact lengths and characters ----------------------------------------------------------------------------
    {
        dab::Ensemble e = sample();
        e.label = "ABCDEFGHIJKLMNOP";  // 16
        e.short_label = "ABCDEFGH";    // 8
        CHECK(dab::validate(e).empty());
        e.label = "ABCDEFGHIJKLMNOPQ";  // 17
        CHECK(dab::validate(e) == "ensemble label must be 1 to 16 printable ASCII characters");
        e.label = "ABCDEFGHIJKLMNOP";
        e.short_label = "ABCDEFGHI";  // 9
        CHECK(dab::validate(e) == "ensemble short label must be at most 8 printable ASCII characters");
        e.short_label.clear();  // a short label is optional
        CHECK(dab::validate(e).empty());
        e.label = " ";  // a blank is printable
        CHECK(dab::validate(e).empty());
        e.label = "~";
        CHECK(dab::validate(e).empty());

        for (const char bad : {'\t', '\n', '\x1F', '\x7F'}) {
            e.label = std::string("A") + bad + "B";
            e.short_label.clear();
            CHECK(dab::validate(e) == "ensemble label must be 1 to 16 printable ASCII characters");
        }
        e.label = std::string("A") + static_cast<char>(0x80);
        CHECK(dab::validate(e) == "ensemble label must be 1 to 16 printable ASCII characters");
        e.label = "OK";
        e.short_label = std::string("O") + static_cast<char>(0xC3);
        CHECK(dab::validate(e) == "ensemble short label must be at most 8 printable ASCII characters");

        // A short label with characters in the wrong order, or one character too many of a kind.
        e.label = "SYNWAVE";
        e.short_label = "EVAWNYS";
        CHECK(dab::validate(e) == "ensemble short label must use characters of the label, in order");
        e.short_label = "SYNWAVEE";
        CHECK(dab::validate(e) == "ensemble short label must use characters of the label, in order");

        // The same rules for a service, with the word "service" in the message.
        e = sample();
        e.services[0].label = "ABCDEFGHIJKLMNOPQ";
        CHECK(dab::validate(e) == "service label must be 1 to 16 printable ASCII characters");
        e.services[0].label = "Lab One";
        e.services[0].short_label = "LabOneXYZ";
        CHECK(dab::validate(e) == "service short label must be at most 8 printable ASCII characters");
        e.services[0].short_label = "One Lab";
        CHECK(dab::validate(e) == "service short label must use characters of the label, in order");
    }

    // ---- Identifiers and numbers: exact limits and messages --------------------------------------------------------------
    {
        dab::Ensemble e = sample();
        e.eid = 1;
        e.services[0].sid = 0xFFFF;
        e.services[0].pty = 31;
        e.services[0].components[0].subchannel_id = 63;
        CHECK(dab::validate(e).empty());
        e.services[0].pty = 32;
        CHECK(dab::validate(e) == "service program type must be between 0 and 31");
        e.services[0].pty = 0;
        e.services[0].components[0].subchannel_id = 64;
        CHECK(dab::validate(e) == "sub-channel ids must be 0 to 63 and unique");
        e.services[0].components[0].subchannel_id = 0;
        CHECK(dab::validate(e).empty());

        // Bit rate: 8 and 192 pass; 0, 7, 12, 200 and 8 more than the top do not.
        for (const unsigned rate : {8U, 16U, 192U}) {
            e.services[0].components[0].bitrate_kbps = rate;
            CHECK(dab::validate(e).empty());
        }
        for (const unsigned rate : {0U, 7U, 9U, 12U, 191U, 193U, 200U}) {
            e.services[0].components[0].bitrate_kbps = rate;
            CHECK(dab::validate(e) == "bit rate must be a multiple of 8 kbit/s from 8 to 192");
        }
        e.services[0].components[0].bitrate_kbps = 72;

        // Audio sample rate: only 32 and 48 kHz.
        for (const unsigned rate : {0U, 16000U, 24000U, 44100U, 48001U, 96000U}) {
            e.services[0].components[0].audio_sample_rate_hz = rate;
            CHECK(dab::validate(e) == "audio sample rate must be 32000 or 48000");
        }
        e.services[0].components[0].audio_sample_rate_hz = 32000;
        CHECK(dab::validate(e).empty());

        // Dynamic label: 128 characters pass, one more does not, and control characters never do.
        e.services[0].components[0].dls = std::string(128, 'x');
        CHECK(dab::validate(e).empty());
        e.services[0].components[0].dls = std::string(129, 'x');
        CHECK(dab::validate(e) == "dynamic label must be at most 128 printable ASCII characters");
        e.services[0].components[0].dls = "two\nlines";
        CHECK(dab::validate(e) == "dynamic label must be at most 128 printable ASCII characters");
        e.services[0].components[0].dls.clear();  // empty is fine
        CHECK(dab::validate(e).empty());

        // Duplicates are found across services too.
        e = sample();
        dab::Service second = e.services[0];
        second.sid = 0xC202;  // new service id, same sub-channel
        e.services.push_back(second);
        CHECK(dab::validate(e) == "sub-channel ids must be 0 to 63 and unique");
        e.services[1].components[0].subchannel_id = 2;
        CHECK(dab::validate(e).empty());
        e.services[1].sid = e.services[0].sid;  // same service id, new sub-channel
        CHECK(dab::validate(e) == "service ids must be non-zero and unique");
        e.services[1].sid = 0;
        CHECK(dab::validate(e) == "service ids must be non-zero and unique");

        // Two components in one service share the sub-channel rule as well.
        e = sample();
        e.services[0].components.push_back(e.services[0].components[0]);
        CHECK(dab::validate(e) == "sub-channel ids must be 0 to 63 and unique");
    }

    // ---- The order of the checks: the first problem found is the one reported --------------------------------------------
    {
        dab::Ensemble e = sample();
        e.eid = 0;
        e.label.clear();
        e.services.clear();
        CHECK(dab::validate(e) == "ensemble id must not be 0");
        e.eid = 1;
        CHECK(dab::validate(e) == "ensemble label must be 1 to 16 printable ASCII characters");
        e.label = "LAB";
        e.short_label.clear();
        CHECK(dab::validate(e) == "the ensemble needs at least one service");
        e = sample();
        e.services[0].components.clear();
        CHECK(dab::validate(e) == "every service needs at least one component");
        e = sample();
        e.services[0].pty = 40;
        e.services[0].components[0].bitrate_kbps = 5;
        CHECK(dab::validate(e) == "service program type must be between 0 and 31");
    }

    // ---- Capacity at the edge with the smallest and the largest sub-channels ----------------------------------------------
    {
        dab::Ensemble e = sample();
        e.services[0].components.clear();
        for (unsigned id = 0; id < 3; ++id) {
            dab::Component big;
            big.subchannel_id = id;
            big.bitrate_kbps = 192;
            big.protection = dab::Protection::P1A;  // 288 units each
            e.services[0].components.push_back(big);
        }
        CHECK(dab::used_capacity_units(e) == 864);
        CHECK(dab::validate(e).empty());
        dab::Component tiny;
        tiny.subchannel_id = 3;
        tiny.bitrate_kbps = 8;
        tiny.protection = dab::Protection::P4A;  // 4 units
        e.services[0].components.push_back(tiny);
        CHECK(dab::used_capacity_units(e) == 868);
        CHECK(dab::validate(e) == "the sub-channels need 868 capacity units, the ensemble has 864");
        // One unit less per big sub-channel is not possible, but a lower protection frees room.
        e.services[0].components[0].protection = dab::Protection::P2A;  // 192 kbit/s at 2-A: 192 units, 96 fewer
        CHECK(dab::used_capacity_units(e) == 772);
        CHECK(dab::validate(e).empty());
        // The capacity is the sum over all services.
        dab::Service other;
        other.sid = 0xC202;
        other.label = "Other";
        dab::Component c;
        c.subchannel_id = 10;
        c.bitrate_kbps = 192;
        c.protection = dab::Protection::P1A;
        other.components.push_back(c);
        e.services.push_back(other);
        CHECK(dab::used_capacity_units(e) == 772 + 288);
        CHECK(dab::validate(e).find("1060 capacity units") != std::string::npos);
    }

    // ---- Reading from text: numbers ---------------------------------------------------------------------------------------
    {
        dab::Ensemble parsed;
        CHECK(dab::parse_ensemble(kBase, parsed).empty());
        CHECK(parsed.eid == 0xC123 && parsed.label == "LAB" && parsed.short_label.empty());
        CHECK(parsed.services.size() == 1 && parsed.services[0].components.size() == 1);
        CHECK(parsed.services[0].components[0].bitrate_kbps == 72);

        // Hexadecimal identifiers, with or without the prefix, at their edges.
        CHECK(dab::parse_ensemble(with_line("eid", "0xFFFF"), parsed).empty() && parsed.eid == 0xFFFF);
        CHECK(dab::parse_ensemble(with_line("eid", "ffff"), parsed).empty() && parsed.eid == 0xFFFF);
        CHECK(dab::parse_ensemble(with_line("eid", "1"), parsed).empty() && parsed.eid == 1);
        CHECK(dab::parse_ensemble(with_line("eid", "10000"), parsed) == "line 2: bad value for eid");
        CHECK(dab::parse_ensemble(with_line("eid", "-1"), parsed) == "line 2: bad value for eid");
        CHECK(dab::parse_ensemble(with_line("eid", "C12G"), parsed) == "line 2: bad value for eid");
        CHECK(dab::parse_ensemble(with_line("eid", ""), parsed) == "line 2: bad value for eid");
        CHECK(dab::parse_ensemble(with_line("eid", "0"), parsed) == "ensemble id must not be 0");
        CHECK(dab::parse_ensemble(with_line("sid", "10000"), parsed) == "line 5: bad value for sid");
        CHECK(dab::parse_ensemble(with_line("sid", "0"), parsed) == "service ids must be non-zero and unique");

        // Decimal numbers: the reader's own ceiling is looser than the model's, so the model reports the larger ones.
        CHECK(dab::parse_ensemble(with_line("pty", "31"), parsed).empty() && parsed.services[0].pty == 31);
        CHECK(dab::parse_ensemble(with_line("pty", "32"), parsed) == "line 7: bad value for pty");
        CHECK(dab::parse_ensemble(with_line("subchannel", "63"), parsed).empty());
        CHECK(dab::parse_ensemble(with_line("subchannel", "64"), parsed) == "sub-channel ids must be 0 to 63 and unique");
        CHECK(dab::parse_ensemble(with_line("subchannel", "1001"), parsed).find("bad value for subchannel") != std::string::npos);
        CHECK(dab::parse_ensemble(with_line("bitrate_kbps", "192"), parsed).empty());
        CHECK(dab::parse_ensemble(with_line("bitrate_kbps", "100000"), parsed) ==
              "bit rate must be a multiple of 8 kbit/s from 8 to 192");
        CHECK(dab::parse_ensemble(with_line("bitrate_kbps", "100001"), parsed).find("bad value for bitrate_kbps") != std::string::npos);
        CHECK(dab::parse_ensemble(with_line("bitrate_kbps", "72.5"), parsed).find("bad value for bitrate_kbps") != std::string::npos);
        CHECK(dab::parse_ensemble(with_line("sample_rate_hz", "32000"), parsed).empty());
        CHECK(dab::parse_ensemble(with_line("sample_rate_hz", "44100"), parsed) == "audio sample rate must be 32000 or 48000");
        CHECK(dab::parse_ensemble(with_line("sample_rate_hz", "1000001"), parsed).find("bad value for sample_rate_hz") != std::string::npos);

        // Protection: exact spelling only.
        for (const char* good : {"1A", "2A", "3A", "4A"}) {
            CHECK(dab::parse_ensemble(with_line("protection", good), parsed).empty());
        }
        for (const char* bad : {"3a", "5A", "A3", "3", "", "3A "}) {
            // "3A " loses its blank when the line is read, so it is the one spelling here that is accepted.
            const std::string result = dab::parse_ensemble(with_line("protection", bad), parsed);
            if (std::string(bad) == "3A ") {
                CHECK(result.empty());
            } else {
                CHECK(result.find("bad value for protection") != std::string::npos);
            }
        }
    }

    // ---- Reading from text: sections, line numbers and the all-or-nothing rule -------------------------------------------
    {
        dab::Ensemble parsed = sample();
        const std::size_t services_before = parsed.services.size();
        const std::string label_before = parsed.label;

        // Nothing, or only comments, is not an ensemble.
        CHECK(dab::parse_ensemble("", parsed) == "ensemble id must not be 0");
        CHECK(dab::parse_ensemble("# only a comment\n", parsed) == "ensemble id must not be 0");

        // Line numbers count blank and comment lines; sections are exact words.
        CHECK(dab::parse_ensemble("# a\n\n[component]\n", parsed) == "line 3: a [component] needs a [service] before it");
        CHECK(dab::parse_ensemble("[Ensemble]\n", parsed) == "line 1: unknown section [Ensemble]");
        CHECK(dab::parse_ensemble("[ensemble] x\n", parsed) == "line 1: unknown section [ensemble] x");
        CHECK(dab::parse_ensemble("[component\n", parsed) == "line 1: unknown section [component");
        CHECK(dab::parse_ensemble("[ensemble]\nlabel\n", parsed) == "line 2: expected key = value");
        CHECK(dab::parse_ensemble("eid = 1\n", parsed) == "line 1: a key needs a section before it");
        CHECK(dab::parse_ensemble("[ensemble]\n[service]\nsid = 1\ncolour = red\n", parsed) == "line 4: unknown service key colour");
        CHECK(dab::parse_ensemble("[ensemble]\n[service]\n[component]\nkind = x\n", parsed) == "line 4: unknown component key kind");
        // A [service] section may follow a component, and a component belongs to the last service.
        CHECK(dab::parse_ensemble("[ensemble]\neid=1\nlabel=A\n[service]\nsid=1\nlabel=S\n[service]\nsid=2\nlabel=T\n"
                                  "[component]\nsubchannel=0\nbitrate_kbps=8\n",
                                  parsed) == "every service needs at least one component");

        // Windows line ends, blanks around the sign and around the value.
        std::string crlf;
        for (const char c : std::string(kBase)) {
            if (c == '\n') {
                crlf += "\r\n";
            } else {
                crlf += c;
            }
        }
        CHECK(dab::parse_ensemble(crlf, parsed).empty());
        CHECK(parsed.eid == 0xC123);
        std::string padded = kBase;
        padded.replace(padded.find("label = SVC"), 11, "label =    Padded   ");
        CHECK(dab::parse_ensemble(padded, parsed).empty() && parsed.services[0].label == "Padded");
        // '#' starts a comment only at the start of a line; an '=' in a value stays in it.
        CHECK(dab::parse_ensemble(with_line("dls", "Artist = Title # not a comment"), parsed).empty());
        CHECK(parsed.services[0].components[0].dls == "Artist = Title # not a comment");
        // A repeated key: the last one wins.
        CHECK(dab::parse_ensemble(with_line("bitrate_kbps", "64") + "bitrate_kbps = 96\n", parsed).empty());
        CHECK(parsed.services[0].components[0].bitrate_kbps == 96);

        // Every refusal leaves the earlier ensemble as it was.
        parsed = sample();
        CHECK(!dab::parse_ensemble(with_line("bitrate_kbps", "70"), parsed).empty());
        CHECK(!dab::parse_ensemble(std::string(kBase) + "colour = red\n", parsed).empty());
        CHECK(!dab::parse_ensemble(with_line("protection", "9Z"), parsed).empty());
        CHECK(parsed.services.size() == services_before && parsed.label == label_before && parsed.eid == 0xC123);
    }
    return 0;
}
