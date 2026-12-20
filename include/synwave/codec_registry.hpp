// =============================================================================
// SYNWAVE - include/synwave/codec_registry.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <set>
#include <string>

namespace synwave::encoder {

// The codecs that can be used. It is empty: no codec has been written yet.
class CodecRegistry {
public:
    // False for an empty or already known name.
    bool add(const std::string& name) { return !name.empty() && names_.insert(name).second; }
    bool has(const std::string& name) const { return names_.count(name) != 0; }
    std::size_t size() const { return names_.size(); }

private:
    std::set<std::string> names_;
};

}  // namespace synwave::encoder
