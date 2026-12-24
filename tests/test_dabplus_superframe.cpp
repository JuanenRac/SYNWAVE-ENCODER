// =============================================================================
// SYNWAVE - tests/test_dabplus_superframe.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/dabplus_superframe.hpp"

#include <string>
#include <vector>

#include "check.hpp"

using namespace synwave::encoder;
using namespace synwave::encoder::dabplus;

namespace {

// Access units of made-up bytes (not audio) that fill a super frame exactly.
std::vector<AccessUnit> filled(const AudioParams& p, unsigned bitrate) {
    const unsigned n = access_units(p);
    const std::size_t total = au_payload_bytes(p, bitrate);
    std::vector<AccessUnit> aus(n);
    for (unsigned i = 0; i < n; ++i) {
        const std::size_t size = total / n + (i < total % n ? 1 : 0);
        for (std::size_t k = 0; k < size; ++k) {
            aus[i].bytes.push_back(static_cast<std::uint8_t>(k * 13 + i * 71 + 5));
        }
    }
    return aus;
}

// Independent check of a code word: evaluate it at the ten roots alpha^0 to alpha^9 of the field with polynomial 0x11D.
bool is_code_word(const std::vector<std::uint8_t>& frame, unsigned s, unsigned row) {
    unsigned root = 1;
    for (unsigned i = 0; i < 10; ++i) {
        unsigned value = 0;
        for (unsigned column = 0; column < 120; ++column) {
            unsigned product = 0;
            unsigned a = value;
            for (unsigned b = root; b != 0; b >>= 1) {
                if ((b & 1U) != 0) {
                    product ^= a;
                }
                a = (a << 1) ^ ((a & 0x80U) != 0 ? 0x11DU : 0U);
            }
            value = product ^ frame[column * s + row];
        }
        if (value != 0) {
            return false;
        }
        root = (root << 1) ^ ((root & 0x80U) != 0 ? 0x11DU : 0U);
    }
    return true;
}

// Independent long division of the message bits followed by the 16 check bits by the Fire code polynomial.
bool divides(const std::vector<std::uint8_t>& frame) {
    std::vector<std::uint8_t> bytes(frame.begin() + 2, frame.begin() + 11);
    bytes.push_back(frame[0]);
    bytes.push_back(frame[1]);
    std::uint32_t rest = 0;
    for (const std::uint8_t byte : bytes) {
        for (int bit = 7; bit >= 0; --bit) {
            rest = (rest << 1) | ((byte >> bit) & 1U);
            if ((rest & 0x10000U) != 0) {
                rest ^= 0x1782FU;
            }
        }
    }
    return rest == 0;
}

}  // namespace

int main() {
    const std::string check_text = "123456789";
    CHECK(au_crc(reinterpret_cast<const std::uint8_t*>(check_text.data()), check_text.size()) == 0xD64E);

    // Known answers, computed apart from the code under test.
    const std::vector<std::uint8_t> nine = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    CHECK(fire_code(nine.data(), nine.size()) == 0x38D4);
    std::array<std::uint8_t, kRsData> ramp{};
    for (std::size_t i = 0; i < ramp.size(); ++i) {
        ramp[i] = static_cast<std::uint8_t>(i);
    }
    CHECK((rs_parity(ramp) == std::array<std::uint8_t, kRsParity>{0xA2, 0x8A, 0x69, 0x0C, 0xEA, 0x30, 0xBD, 0xD4, 0xA3, 0x5C}));

    AudioParams p;
    CHECK(access_units(p) == 3 && first_au_start(3) == 6);
    CHECK(subchannel_index(64) == 8 && subchannel_index(0) == 0 && subchannel_index(12) == 0 && subchannel_index(200) == 0);
    CHECK(au_payload_bytes(p, 64) == 8 * 110 - 6 - 6);

    // Every combination of the settings at several bit rates: the right size, checked codes and the same units back.
    for (const bool dac_48k : {false, true}) {
        for (const bool sbr : {false, true}) {
            for (const unsigned bitrate : {8U, 64U, 192U}) {
                AudioParams q;
                q.dac_48k = dac_48k;
                q.sbr = sbr;
                const std::vector<AccessUnit> aus = filled(q, bitrate);
                std::vector<std::uint8_t> frame;
                CHECK(build_super_frame(q, bitrate, aus, frame).empty());
                CHECK(frame.size() == bitrate / 8 * 120);
                CHECK(divides(frame));
                for (unsigned row = 0; row < bitrate / 8; ++row) {
                    CHECK(is_code_word(frame, bitrate / 8, row));
                }
                SuperFrame read;
                CHECK(read_super_frame(frame, bitrate, read).empty());
                CHECK(read.params.dac_48k == dac_48k && read.params.sbr == sbr && read.aus.size() == aus.size());
                for (std::size_t i = 0; i < aus.size(); ++i) {
                    CHECK(read.aus[i].bytes == aus[i].bytes);
                }
            }
        }
    }

    // The header bytes for 48 kHz, SBR, stereo: parameters, then two 12-bit start positions.
    std::vector<AccessUnit> aus(3);
    aus[0].bytes.assign(300, 1);
    aus[1].bytes.assign(300, 2);
    aus[2].bytes.assign(au_payload_bytes(p, 64) - 600, 3);
    std::vector<std::uint8_t> frame;
    CHECK(build_super_frame(p, 64, aus, frame).empty());
    CHECK(frame[2] == 0x70);
    CHECK(frame[3] == 0x13 && frame[4] == 0x42 && frame[5] == 0x62);  // 308 and 610
    CHECK(frame[6] == 1 && frame[308] == 2 && frame[610] == 3);

    // Damage is noticed.
    SuperFrame read;
    for (const std::size_t at : {std::size_t{0}, std::size_t{2}, std::size_t{100}, frame.size() - 1}) {
        std::vector<std::uint8_t> damaged = frame;
        damaged[at] ^= 0x01;
        CHECK(!read_super_frame(damaged, 64, read).empty());
    }
    CHECK(read.aus.empty());
    CHECK(!read_super_frame(frame, 72, read).empty());

    // Refusals leave the output as it was.
    const std::vector<std::uint8_t> kept = frame;
    std::vector<AccessUnit> wrong = aus;
    wrong[2].bytes.pop_back();
    CHECK(!build_super_frame(p, 64, wrong, frame).empty());
    wrong = aus;
    wrong.pop_back();
    CHECK(!build_super_frame(p, 64, wrong, frame).empty());
    wrong = aus;
    wrong[0].bytes.clear();
    CHECK(!build_super_frame(p, 64, wrong, frame).empty());
    CHECK(!build_super_frame(p, 200, aus, frame).empty());
    AudioParams bad = p;
    bad.ps = true;  // needs a mono core
    CHECK(!build_super_frame(bad, 64, aus, frame).empty() && au_payload_bytes(bad, 64) == 0);
    bad.stereo = false;
    CHECK(validate(bad).empty());
    bad.mpeg_surround = 3;
    CHECK(!validate(bad).empty());
    CHECK(frame == kept);
    return 0;
}
