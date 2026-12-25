// =============================================================================
// SYNWAVE - include/synwave/slide_fit.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#ifdef SYNWAVE_SLIDE_FIT
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <jpeglib.h>
#include <png.h>
#endif

#include "synwave/mot.hpp"

// Makes a picture of any size fit for the slideshow (ETSI TS 101 499, simple profile: JPEG or PNG of at most 320 x 240
// points and 51200 bytes). A picture that already fits is left byte for byte as it is; any other JPEG or PNG is scaled down
// to fit, keeping its shape, and coded again as a baseline JPEG with the best quality that stays within the size. It needs
// libjpeg and libpng when the program is built; without them nothing is converted and `slide_fit_available` is false.
namespace synwave::encoder::pad {

constexpr unsigned kSlideWidth = 320;
constexpr unsigned kSlideHeight = 240;
constexpr std::size_t kSourceMaxBytes = 16U << 20;  // the largest file that is read to be converted
constexpr std::size_t kSourceMaxPoints = 25000000;  // and the largest picture, after the scaling of the JPEG decoder

struct Picture {
    unsigned width = 0;
    unsigned height = 0;
    std::vector<std::uint8_t> rgb;  // three bytes a point, row by row
};

struct FittedSlide {
    std::vector<std::uint8_t> bytes;
    unsigned width = 0;
    unsigned height = 0;
    unsigned quality = 0;  // 0: the picture was left as it was
};

#ifdef SYNWAVE_SLIDE_FIT
constexpr bool slide_fit_available = true;

namespace detail {

struct JpegErrors {
    jpeg_error_mgr base;
    std::jmp_buf back;
};

inline void jpeg_failed(j_common_ptr state) { std::longjmp(reinterpret_cast<JpegErrors*>(state->err)->back, 1); }
inline void jpeg_quiet(j_common_ptr) {}

// The size and the kind of coding of a JPEG; false when its header cannot be read.
inline bool jpeg_shape(const std::vector<std::uint8_t>& data, unsigned& width, unsigned& height, bool& progressive) {
    jpeg_decompress_struct state{};
    JpegErrors errors{};
    state.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = jpeg_failed;
    errors.base.output_message = jpeg_quiet;
    if (setjmp(errors.back) != 0) {
        jpeg_destroy_decompress(&state);
        return false;
    }
    jpeg_create_decompress(&state);
    jpeg_mem_src(&state, data.data(), static_cast<unsigned long>(data.size()));
    jpeg_read_header(&state, TRUE);
    width = state.image_width;
    height = state.image_height;
    progressive = state.progressive_mode != 0;
    jpeg_destroy_decompress(&state);
    return true;
}

// Decodes a JPEG to RGB, letting the decoder halve it while it stays at least twice the slide.
inline bool read_jpeg(const std::vector<std::uint8_t>& data, Picture& out) {
    jpeg_decompress_struct state{};
    JpegErrors errors{};
    state.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = jpeg_failed;
    errors.base.output_message = jpeg_quiet;
    if (setjmp(errors.back) != 0) {
        jpeg_destroy_decompress(&state);
        return false;
    }
    jpeg_create_decompress(&state);
    jpeg_mem_src(&state, data.data(), static_cast<unsigned long>(data.size()));
    jpeg_read_header(&state, TRUE);
    state.out_color_space = JCS_RGB;  // a CMYK picture fails here and is refused
    state.scale_num = 1;
    state.scale_denom = 1;
    while (state.scale_denom < 8 && state.image_width / (state.scale_denom * 2) >= 2 * kSlideWidth &&
           state.image_height / (state.scale_denom * 2) >= 2 * kSlideHeight) {
        state.scale_denom *= 2;
    }
    jpeg_calc_output_dimensions(&state);
    if (static_cast<std::size_t>(state.output_width) * state.output_height > kSourceMaxPoints) {
        jpeg_destroy_decompress(&state);
        return false;
    }
    jpeg_start_decompress(&state);
    out.width = state.output_width;
    out.height = state.output_height;
    out.rgb.resize(static_cast<std::size_t>(out.width) * out.height * 3);
    while (state.output_scanline < state.output_height) {
        JSAMPROW row = out.rgb.data() + static_cast<std::size_t>(state.output_scanline) * out.width * 3;
        jpeg_read_scanlines(&state, &row, 1);
    }
    jpeg_finish_decompress(&state);
    jpeg_destroy_decompress(&state);
    return true;
}

// Decodes a PNG to RGB; what is transparent is put over black.
inline bool read_png(const std::vector<std::uint8_t>& data, Picture& out) {
    png_image image;
    std::memset(&image, 0, sizeof image);
    image.version = PNG_IMAGE_VERSION;
    if (png_image_begin_read_from_memory(&image, data.data(), data.size()) == 0) {
        return false;
    }
    if (static_cast<std::size_t>(image.width) * image.height > kSourceMaxPoints) {
        png_image_free(&image);
        return false;
    }
    image.format = PNG_FORMAT_RGB;
    out.width = image.width;
    out.height = image.height;
    out.rgb.resize(static_cast<std::size_t>(out.width) * out.height * 3);
    const png_color black = {0, 0, 0};
    if (png_image_finish_read(&image, &black, out.rgb.data(), 0, nullptr) == 0) {
        png_image_free(&image);
        return false;
    }
    return true;
}

inline bool write_jpeg(const Picture& picture, unsigned quality, std::vector<std::uint8_t>& out) {
    jpeg_compress_struct state{};
    JpegErrors errors{};
    unsigned char* buffer = nullptr;
    unsigned long size = 0;
    state.err = jpeg_std_error(&errors.base);
    errors.base.error_exit = jpeg_failed;
    errors.base.output_message = jpeg_quiet;
    if (setjmp(errors.back) != 0) {
        jpeg_destroy_compress(&state);
        std::free(buffer);
        return false;
    }
    jpeg_create_compress(&state);
    jpeg_mem_dest(&state, &buffer, &size);
    state.image_width = picture.width;
    state.image_height = picture.height;
    state.input_components = 3;
    state.in_color_space = JCS_RGB;
    jpeg_set_defaults(&state);
    jpeg_set_quality(&state, static_cast<int>(quality), TRUE);
    state.optimize_coding = TRUE;
    jpeg_start_compress(&state, TRUE);
    while (state.next_scanline < state.image_height) {
        JSAMPROW row = const_cast<JSAMPROW>(picture.rgb.data() + static_cast<std::size_t>(state.next_scanline) * picture.width * 3);
        jpeg_write_scanlines(&state, &row, 1);
    }
    jpeg_finish_compress(&state);
    jpeg_destroy_compress(&state);
    out.assign(buffer, buffer + size);
    std::free(buffer);
    return true;
}

}  // namespace detail

// Area average: each point of the result is the mean of the part of the source it covers. Only for making smaller.
inline Picture scale_down(const Picture& in, unsigned width, unsigned height) {
    Picture out;
    out.width = width;
    out.height = height;
    out.rgb.resize(static_cast<std::size_t>(width) * height * 3);
    // In units of 1/width of a source column and 1/height of a source row, so that the weights are whole numbers.
    for (unsigned y = 0; y < height; ++y) {
        const std::uint64_t top = static_cast<std::uint64_t>(y) * in.height;
        const std::uint64_t bottom = top + in.height;
        for (unsigned x = 0; x < width; ++x) {
            const std::uint64_t left = static_cast<std::uint64_t>(x) * in.width;
            const std::uint64_t right = left + in.width;
            std::uint64_t sum[3] = {};
            for (std::uint64_t row = top / height; row * height < bottom; ++row) {
                const std::uint64_t tall = std::min(bottom, (row + 1) * height) - std::max(top, row * height);
                for (std::uint64_t column = left / width; column * width < right; ++column) {
                    const std::uint64_t wide = std::min(right, (column + 1) * width) - std::max(left, column * width);
                    const std::uint8_t* point = in.rgb.data() + (row * in.width + column) * 3;
                    for (unsigned c = 0; c < 3; ++c) {
                        sum[c] += wide * tall * point[c];
                    }
                }
            }
            const std::uint64_t area = static_cast<std::uint64_t>(in.width) * in.height;
            for (unsigned c = 0; c < 3; ++c) {
                out.rgb[(static_cast<std::size_t>(y) * width + x) * 3 + c] = static_cast<std::uint8_t>((sum[c] + area / 2) / area);
            }
        }
    }
    return out;
}

// An empty string on success; otherwise the problem, and `out` is left unchanged.
inline std::string fit_slide(const std::vector<std::uint8_t>& source, FittedSlide& out) {
    const unsigned subtype = image_subtype(source);
    if (subtype == 0 || source.size() > kSourceMaxBytes) {
        return "not a JPEG or PNG picture, or too large a file";
    }
    unsigned width = 0;
    unsigned height = 0;
    bool progressive = false;
    if (subtype == 1) {
        if (!detail::jpeg_shape(source, width, height, progressive)) {
            return "the JPEG picture cannot be read";
        }
    } else if (source.size() >= 24) {  // the size is at the start of the header chunk of a PNG
        for (int i = 0; i < 4; ++i) {
            width = (width << 8) | source[16 + i];
            height = (height << 8) | source[20 + i];
        }
    }
    if (width == 0 || height == 0) {
        return "the picture has no size";
    }
    if (source.size() <= kSlideMaxBytes && width <= kSlideWidth && height <= kSlideHeight && !progressive) {
        out = {source, width, height, 0};
        return std::string();
    }
    Picture picture;
    if (!(subtype == 1 ? detail::read_jpeg(source, picture) : detail::read_png(source, picture))) {
        return "the picture cannot be read, or has too many points";
    }
    if (picture.width > kSlideWidth || picture.height > kSlideHeight) {
        // The side that sticks out most sets the scale.
        const bool wide = static_cast<std::uint64_t>(picture.width) * kSlideHeight >= static_cast<std::uint64_t>(picture.height) * kSlideWidth;
        const auto other = [](std::uint64_t side, std::uint64_t to, std::uint64_t from) {
            return static_cast<unsigned>(std::max<std::uint64_t>(1, (side * to + from / 2) / from));
        };
        const unsigned new_width = wide ? kSlideWidth : other(picture.width, kSlideHeight, picture.height);
        const unsigned new_height = wide ? other(picture.height, kSlideWidth, picture.width) : kSlideHeight;
        picture = scale_down(picture, new_width, new_height);
    }
    for (const unsigned quality : {90U, 85U, 75U, 65U, 55U, 45U, 35U, 25U, 15U}) {
        std::vector<std::uint8_t> bytes;
        if (!detail::write_jpeg(picture, quality, bytes)) {
            return "the picture cannot be coded";
        }
        if (bytes.size() <= kSlideMaxBytes) {
            out = {std::move(bytes), picture.width, picture.height, quality};
            return std::string();
        }
    }
    return "the picture does not fit in the size of a slide";
}

#else
constexpr bool slide_fit_available = false;

inline std::string fit_slide(const std::vector<std::uint8_t>&, FittedSlide&) {
    return "this build cannot convert pictures: it was made without libjpeg and libpng";
}
#endif

}  // namespace synwave::encoder::pad
