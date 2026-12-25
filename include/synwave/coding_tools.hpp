// =============================================================================
// SYNWAVE - include/synwave/coding_tools.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

namespace synwave::encoder {

// The further tools of the AAC and HE-AAC encoder. Each is off unless asked for: with all of them off the output is that of
// the encoder without them, byte for byte. Checked with software decoders only; none has been judged by listening.
struct CodingTools {
    bool tns = false;         // temporal noise shaping in the AAC core (aac_tns.hpp)
    bool harmonics = false;   // SBR: a sinusoid added where the high band has a tone that the copy of the low band misses
    bool transients = false;  // SBR: a time grid with a border at the attack
    bool coupling = false;    // SBR: the two channels of a pair as a level and a balance
    bool phase = false;       // parametric stereo: the phases between the sides in the low bands
    bool header_once = false;  // SBR and parametric stereo headers in the first access unit of a super frame only
};

}  // namespace synwave::encoder
