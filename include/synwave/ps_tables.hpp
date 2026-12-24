// =============================================================================
// SYNWAVE - include/synwave/ps_tables.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// Written by tools/derive_ps_tables.py - do not edit. Two parametric stereo Huffman code books of ISO/IEC 14496-3
// (coarse intensity differences and coherence along frequency), established by observing a decoder as a black box; no
// code of another encoder or decoder was read.
#pragma once

#include <array>

#include "synwave/aac_tables.hpp"

namespace synwave::encoder::ps::tables {

using synwave::encoder::aac::tables::Code;

inline constexpr std::array<Code, 29> kIidCoarse = {{
    {0x1fffb, 17}, {0x1fffc, 17}, {0x1fffd, 17}, {0x1fffa, 17}, {0xfffc, 16}, {0x7ffc, 15}, {0x1ffd, 13}, {0x3fe, 10},
    {0x1fe, 9}, {0x7e, 7}, {0x3c, 6}, {0x1d, 5}, {0xd, 4}, {0x5, 3}, {0x0, 1}, {0x4, 3},
    {0xc, 4}, {0x1c, 5}, {0x3d, 6}, {0x3e, 6}, {0xfe, 8}, {0x7fe, 11}, {0x1ffc, 13}, {0x3ffc, 14},
    {0x3ffd, 14}, {0x7ffd, 15}, {0x1fffe, 17}, {0x3fffe, 18}, {0x3ffff, 18},
}};

inline constexpr std::array<Code, 15> kIcc = {{
    {0x3fff, 14}, {0x3ffe, 14}, {0xffe, 12}, {0x3fe, 10}, {0x7e, 7}, {0x1e, 5}, {0x6, 3}, {0x0, 1},
    {0x2, 2}, {0xe, 4}, {0x3e, 6}, {0xfe, 8}, {0x1fe, 9}, {0x7fe, 11}, {0x1ffe, 13},
}};

}  // namespace synwave::encoder::ps::tables
