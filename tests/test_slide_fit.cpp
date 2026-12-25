// =============================================================================
// SYNWAVE - tests/test_slide_fit.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include <cstdint>
#include <cstdio>
#include <vector>

#include "check.hpp"
#include "synwave/slide_fit.hpp"

using namespace synwave::encoder;

int main() {
    pad::FittedSlide out;
    const std::vector<std::uint8_t> text = {'n', 'o', 't', ' ', 'a', ' ', 'p', 'i', 'c', 't', 'u', 'r', 'e'};
    CHECK(!pad::fit_slide(text, out).empty());
    CHECK(out.bytes.empty());
#ifdef SYNWAVE_SLIDE_FIT
    // A large picture of noise with a red left half, made with libjpeg itself.
    pad::Picture picture;
    picture.width = 1600;
    picture.height = 900;
    picture.rgb.resize(static_cast<std::size_t>(1600) * 900 * 3);
    std::uint32_t state = 1;
    for (std::size_t i = 0; i < picture.rgb.size(); ++i) {
        state = state * 1103515245U + 12345U;
        const bool left = (i / 3) % 1600 < 800;
        const unsigned noise = (state >> 16) & 63U;
        picture.rgb[i] = static_cast<std::uint8_t>(left && i % 3 == 0 ? 190 + noise : left ? noise : 60 + noise);
    }
    std::vector<std::uint8_t> large;
    CHECK(pad::detail::write_jpeg(picture, 95, large));
    CHECK(large.size() > pad::kSlideMaxBytes);
    CHECK(pad::fit_slide(large, out).empty());
    CHECK(out.width == 320 && out.height == 180 && out.quality != 0);
    CHECK(!out.bytes.empty() && out.bytes.size() <= pad::kSlideMaxBytes);
    CHECK(pad::image_subtype(out.bytes) == 1);
    pad::Picture back;
    CHECK(pad::detail::read_jpeg(out.bytes, back));
    CHECK(back.width == 320 && back.height == 180);
    const std::size_t left_point = (90 * 320 + 40) * 3;
    const std::size_t right_point = (90 * 320 + 280) * 3;
    CHECK(back.rgb.size() > right_point + 2);
    CHECK(back.rgb[left_point] > 170 && back.rgb[left_point + 1] < 90);
    CHECK(back.rgb[right_point] < 140);

    // A picture that already fits is left byte for byte.
    const std::vector<std::uint8_t> fitted = out.bytes;
    CHECK(pad::fit_slide(fitted, out).empty());
    CHECK(out.bytes == fitted && out.quality == 0);

    // A damaged picture is refused, not converted.
    std::vector<std::uint8_t> broken(large.begin(), large.begin() + 100);
    pad::FittedSlide untouched;
    CHECK(!pad::fit_slide(broken, untouched).empty());

    // Area average of a chess board of single points is mid grey.
    pad::Picture board;
    board.width = 8;
    board.height = 8;
    for (unsigned i = 0; i < 64; ++i) {
        const std::uint8_t value = ((i / 8 + i) % 2) != 0 ? 200 : 100;
        board.rgb.insert(board.rgb.end(), {value, value, value});
    }
    const pad::Picture half = pad::scale_down(board, 4, 4);
    CHECK(half.rgb.size() == 48);
    for (const std::uint8_t value : half.rgb) {
        CHECK(value == 150);
    }
#else
    CHECK(!pad::slide_fit_available);
    std::puts("slide conversion is not in this build");
#endif
    return 0;
}
