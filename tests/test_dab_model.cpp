// =============================================================================
// SYNWAVE - tests/test_dab_model.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/dab_model.hpp"

#include <string>

#include "check.hpp"

#ifndef SYNWAVE_ENCODER_EXAMPLE_ENSEMBLE
#error "SYNWAVE_ENCODER_EXAMPLE_ENSEMBLE must name docs/examples/ensemble.conf"
#endif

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
    service.pty = 10;
    dab::Component component;
    component.subchannel_id = 1;
    component.bitrate_kbps = 72;
    component.protection = dab::Protection::P3A;
    component.dls = "Now playing";
    service.components.push_back(component);
    e.services.push_back(service);
    return e;
}

}  // namespace

int main() {
    // Sub-channel sizes: 8 kbit/s steps times 12, 8, 6 or 4.
    CHECK(dab::capacity_units(8, dab::Protection::P1A) == 12);
    CHECK(dab::capacity_units(72, dab::Protection::P3A) == 54);
    CHECK(dab::capacity_units(128, dab::Protection::P2A) == 128);
    CHECK(dab::capacity_units(192, dab::Protection::P4A) == 96);

    // Short labels use the label's characters in order.
    CHECK(dab::is_short_label_of("SYNWAVE LAB", "SYNWAVE"));
    CHECK(dab::is_short_label_of("SYNWAVE LAB", "SYNLAB"));
    CHECK(dab::is_short_label_of("SYNWAVE LAB", ""));
    CHECK(!dab::is_short_label_of("SYNWAVE LAB", "LABSYN"));
    CHECK(!dab::is_short_label_of("SYNWAVE LAB", "SYNWAVEX"));

    // A good ensemble.
    dab::Ensemble e = sample();
    CHECK(dab::validate(e).empty());
    CHECK(dab::used_capacity_units(e) == 54);

    // Each rule, one at a time.
    dab::Ensemble bad = sample();
    bad.eid = 0;
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.label.clear();
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.label = "THIS LABEL IS TOO LONG";
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.short_label = "ZZZ";
    CHECK(dab::validate(bad).find("short label") != std::string::npos);
    bad = sample();
    bad.services.clear();
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].sid = 0;
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services.push_back(bad.services[0]);  // same service id, same sub-channel
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].pty = 32;
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].components.clear();
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].components[0].subchannel_id = 64;
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].components[0].bitrate_kbps = 70;
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].components[0].bitrate_kbps = 200;
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].components[0].audio_sample_rate_hz = 44100;
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].components[0].dls = std::string(129, 'x');
    CHECK(!dab::validate(bad).empty());
    bad = sample();
    bad.services[0].components[0].dls = std::string(128, 'x');
    CHECK(dab::validate(bad).empty());

    // Capacity: ten 96 kbit/s components at 3-A need 720 units; adding a ninth... fill to the edge and over it.
    bad = sample();
    bad.services[0].components.clear();
    for (unsigned id = 0; id < 12; ++id) {
        dab::Component c;
        c.subchannel_id = id;
        c.bitrate_kbps = 96;
        c.protection = dab::Protection::P3A;  // 72 units each
        bad.services[0].components.push_back(c);
    }
    CHECK(dab::used_capacity_units(bad) == 864);
    CHECK(dab::validate(bad).empty());
    bad.services[0].components[0].protection = dab::Protection::P2A;  // 96 units: 888 in all
    CHECK(dab::used_capacity_units(bad) == 888);
    CHECK(dab::validate(bad).find("888 capacity units") != std::string::npos);

    // Reading an ensemble from text.
    dab::Ensemble parsed;
    CHECK(dab::parse_ensemble("# one service\n[ensemble]\neid = 0xC123\nlabel = SYNWAVE LAB\nshort_label = SYNWAVE\n"
                              "[service]\nsid = C201\nlabel = Lab One\npty = 10\n"
                              "[component]\nsubchannel = 1\nbitrate_kbps = 72\nprotection = 3A\nsample_rate_hz = 48000\ndls = Now = playing\n"
                              "[service]\nsid = C202\nlabel = Lab Two\n"
                              "[component]\nsubchannel = 2\nbitrate_kbps = 48\nprotection = 1A\nsample_rate_hz = 32000\n",
                              parsed)
              .empty());
    CHECK(parsed.eid == 0xC123);
    CHECK(parsed.services.size() == 2);
    CHECK(parsed.services[0].sid == 0xC201);
    CHECK(parsed.services[0].components[0].dls == "Now = playing");
    CHECK(parsed.services[1].components[0].protection == dab::Protection::P1A);
    CHECK(parsed.services[1].components[0].audio_sample_rate_hz == 32000);
    CHECK(dab::used_capacity_units(parsed) == 54 + 72);

    // Bad texts say where, and leave the ensemble alone.
    const dab::Ensemble kept = parsed;
    CHECK(dab::parse_ensemble("[component]\n", parsed) == "line 1: a [component] needs a [service] before it");
    CHECK(dab::parse_ensemble("[mux]\n", parsed) == "line 1: unknown section [mux]");
    CHECK(dab::parse_ensemble("label = x\n", parsed) == "line 1: a key needs a section before it");
    CHECK(dab::parse_ensemble("[ensemble]\neid = 0xC123\ncolour = red\n", parsed) == "line 3: unknown ensemble key colour");
    CHECK(dab::parse_ensemble("[ensemble]\neid = xyz\n", parsed) == "line 2: bad value for eid");
    CHECK(dab::parse_ensemble("[ensemble]\neid = 1\nlabel = A\n[service]\nsid = 1\nlabel = B\n[component]\nprotection = 9Z\n", parsed) ==
          "line 8: bad value for protection");
    CHECK(dab::parse_ensemble("[ensemble]\neid = 1\nlabel = A\n", parsed) == "the ensemble needs at least one service");
    CHECK(parsed.services.size() == kept.services.size());

    // The example shipped in docs/ is valid.
    dab::Ensemble example;
    CHECK(dab::parse_ensemble(synwave::test::read_file(SYNWAVE_ENCODER_EXAMPLE_ENSEMBLE), example).empty());
    return 0;
}
