// =============================================================================
// SYNWAVE - tests/test_codec_registry.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/codec_registry.hpp"

#include <cstdio>

#define CHECK(condition) do { if (!(condition)) { std::printf("FAIL line %d\n", __LINE__); return 1; } } while (false)

int main() {
    synwave::encoder::CodecRegistry registry;
    CHECK(registry.size() == 0);
    CHECK(!registry.has("any"));
    CHECK(!registry.add(""));
    CHECK(registry.add("test-only"));
    CHECK(!registry.add("test-only"));
    CHECK(registry.size() == 1);
    return 0;
}
