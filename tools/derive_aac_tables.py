#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/derive_aac_tables.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Establishes the AAC Huffman code books (ISO/IEC 14496-3) by observing a decoder as a black box.

Small access units are written bit by bit, decoded by the system's libfaad2 and the coefficients are recovered from the PCM.
No source code of any decoder or encoder is read or used. The result is checked (every book must be a complete prefix code with
every value exactly once) and written to include/synwave/aac_tables.hpp. It is a development tool: nothing of the decoder is
linked into or distributed with SYNWAVE.

    python3 tools/derive_aac_tables.py            write the header
    python3 tools/derive_aac_tables.py --check    fail when the header does not match
"""

import ctypes
import ctypes.util
import math
import pathlib
import sys

import numpy as np

N = 960
GAIN = 140  # global gain of every probe
FAAD_FMT_FLOAT = 4


class Info(ctypes.Structure):
    _fields_ = [("bytesconsumed", ctypes.c_ulong), ("samples", ctypes.c_ulong), ("channels", ctypes.c_ubyte),
                ("error", ctypes.c_ubyte), ("samplerate", ctypes.c_ulong), ("rest", ctypes.c_ubyte * 2048)]


class Config(ctypes.Structure):
    _fields_ = [("defObjectType", ctypes.c_ubyte), ("defSampleRate", ctypes.c_ulong), ("outputFormat", ctypes.c_ubyte),
                ("downMatrix", ctypes.c_ubyte), ("useOldADTSFormat", ctypes.c_ubyte),
                ("dontUpSampleImplicitSBR", ctypes.c_ubyte)]


faad = ctypes.CDLL(ctypes.util.find_library("faad") or "libfaad.so.2")
faad.NeAACDecOpen.restype = ctypes.c_void_p
faad.NeAACDecGetCurrentConfiguration.restype = ctypes.POINTER(Config)
faad.NeAACDecGetCurrentConfiguration.argtypes = [ctypes.c_void_p]
faad.NeAACDecSetConfiguration.argtypes = [ctypes.c_void_p, ctypes.POINTER(Config)]
faad.NeAACDecInit2.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                               ctypes.POINTER(ctypes.c_ubyte)]
faad.NeAACDecDecode.restype = ctypes.c_void_p
faad.NeAACDecDecode.argtypes = [ctypes.c_void_p, ctypes.POINTER(Info), ctypes.c_char_p, ctypes.c_ulong]
faad.NeAACDecClose.argtypes = [ctypes.c_void_p]


def pack(bits):
    bits += "0" * (-len(bits) % 8)
    return int(bits, 2).to_bytes(len(bits) // 8, "big")


def field(value, width):
    return format(value, "0%db" % width)


# AudioSpecificConfig: AAC LC, 48 kHz, one channel, 960 samples.
ASC = pack(field(2, 5) + field(3, 4) + field(1, 4) + "100")
# Mono element with no scale factor band.
SILENT = pack("000" + "0000" + field(0, 8) + "0" + "00" + "0" + field(0, 6) + "0" + "000" + "111")

n = np.arange(2 * N)
window = np.sin(math.pi * (n + 0.5) / (2 * N))
basis = np.array([window * np.cos(2 * math.pi / (2 * N) * (n + (N + 1) / 2) * (k + 0.5)) for k in range(8)])


def decode(unit):
    """The first 8 coefficients that the decoder makes of one access unit, or None when it refuses it."""
    handle = faad.NeAACDecOpen()
    try:
        config = faad.NeAACDecGetCurrentConfiguration(handle)
        config.contents.outputFormat = FAAD_FMT_FLOAT
        faad.NeAACDecSetConfiguration(handle, config)
        rate, channels = ctypes.c_ulong(), ctypes.c_ubyte()
        if faad.NeAACDecInit2(handle, ASC, len(ASC), ctypes.byref(rate), ctypes.byref(channels)) < 0:
            raise RuntimeError("the decoder refuses the configuration")
        pcm = []
        for data in (SILENT, unit, SILENT):
            info = Info()
            out = faad.NeAACDecDecode(handle, ctypes.byref(info), data, len(data))
            if info.error:
                return None
            if info.samples:
                raw = np.ctypeslib.as_array(ctypes.cast(out, ctypes.POINTER(ctypes.c_float)), (info.samples,))
                pcm.append(np.array(raw[:: info.channels], dtype=np.float64))
        y = np.concatenate(pcm)[-2 * N:]
        return 2.0 * 32768.0 * basis.dot(y)
    finally:
        faad.NeAACDecClose(handle)


def access_unit(book, scale_factor_bits, spectrum_bits):
    head = "000" + "0000" + field(GAIN, 8) + "0" + "00" + "0" + field(1, 6) + "0"
    return pack(head + field(book, 4) + field(1, 5) + scale_factor_bits + "000" + spectrum_bits + "111")


# book: (values per codeword, lowest value, highest value, signed)
BOOKS = {1: (4, -1, 1, True), 2: (4, -1, 1, True), 3: (4, 0, 2, False), 4: (4, 0, 2, False), 5: (2, -4, 4, True),
         6: (2, -4, 4, True), 7: (2, 0, 7, False), 8: (2, 0, 7, False), 9: (2, 0, 12, False), 10: (2, 0, 12, False),
         11: (2, 0, 16, False)}
UNIT = 2.0 ** (0.25 * (GAIN - 100))


def values_of(coefficients, gain_steps=0):
    """The four quantised values of the first band, or None when the output is not such a band."""
    if coefficients is None:
        return None
    out = []
    for x in coefficients[:4]:
        magnitude = (abs(x) / (UNIT * 2.0 ** (0.25 * gain_steps))) ** 0.75
        whole = round(magnitude)
        if abs(magnitude - whole) > 0.02:
            return None
        out.append(int(whole) * (1 if x >= 0 else -1))
    if any(abs(x) > 0.02 * UNIT * 2.0 ** (0.25 * gain_steps) for x in coefficients[4:]):
        return None
    return tuple(out)


def try_word(book, word, nonzero):
    """The tuple that `word` stands for, when the decoder agrees that it has `nonzero` values needing a sign."""
    size, low, high, signed = BOOKS[book]
    repeat = 4 // size
    found = None
    for sign in ("0", "1"):
        escapes = range(0, size + 1) if book == 11 else (0,)
        got = None
        for count in escapes:
            if count > nonzero:
                break
            chunk = word + sign * nonzero + "00000" * count
            values = values_of(decode(access_unit(book, "0", chunk * repeat + ("" if signed else ""))))
            if values is None:
                continue
            first = values[:size]
            if values != first * repeat:
                continue
            if sum(1 for v in first if abs(v) == 16) != (count if book == 11 else 0):
                continue
            if not signed:
                if sum(1 for v in first if v != 0) != nonzero:
                    continue
                if any((v < 0) != (sign == "1") for v in first if v != 0):
                    continue
            if any(v > high or v < low for v in (first if signed else [abs(v) for v in first])):
                continue
            got = tuple(abs(v) for v in first) if not signed else first
            break
        if got is None or (found is not None and got != found):
            return None
        found = got
        if signed or nonzero == 0:
            break
    return found


def walk(find, longest):
    """Every codeword of a Huffman tree. `find(word)` returns the value of `word` when it is a whole codeword."""
    table = {}
    nodes = [""]
    while nodes:
        prefix = nodes.pop()
        for length in range(max(len(prefix), 1), longest + 1):
            word = prefix + "1" * (length - len(prefix))
            value = find(word)
            if value is not None:
                break
        else:
            raise RuntimeError("no codeword under prefix '%s'" % prefix)
        if value in table:
            raise RuntimeError("value %r found twice (%s, %s)" % (value, table[value], word))
        table[value] = word
        nodes.extend(word[:j] + "0" for j in range(len(prefix), len(word)))
    if sum(2.0 ** -len(w) for w in table.values()) != 1.0:
        raise RuntimeError("not a complete prefix code")
    return table


def spectral_book(book):
    size, low, high, signed = BOOKS[book]
    counts = (0,) if signed else range(0, size + 1)

    def find(word):
        for nonzero in counts:
            value = try_word(book, word, nonzero)
            if value is not None:
                return value
        return None

    table = walk(find, 16)
    span = high - low + 1
    if len(table) != span ** size:
        raise RuntimeError("book %d has %d values" % (book, len(table)))
    ordered = [None] * (span ** size)
    for value, word in table.items():
        index = 0
        for v in value:
            index = index * span + (v - low)
        ordered[index] = word
    return ordered


def scale_factor_book(book1):
    def index_of(value):
        index = 0
        for v in value:
            index = index * 3 + (v + 1)
        return index

    probes = [((1, 0, 0, 0), book1[index_of((1, 0, 0, 0))]), ((0, 0, -1, 0), book1[index_of((0, 0, -1, 0))])]

    def find(word):
        difference = None
        for expected, spectrum in probes:
            x = decode(access_unit(1, word, spectrum))
            if x is None:
                return None
            peak = max(abs(v) for v in x[:4])
            if peak <= 0.0:
                return None
            steps = 4.0 * math.log2(peak / UNIT)
            whole = round(steps)
            if abs(steps - whole) > 0.05 or not -60 <= whole <= 60 or (difference is not None and whole != difference):
                return None
            if values_of(x, whole) != expected:
                return None
            difference = whole
        return difference

    table = walk(find, 19)
    if sorted(table) != list(range(-60, 61)):
        raise RuntimeError("scale factor book has %d values" % len(table))
    return [table[d] for d in range(-60, 61)]


def header(books, scale_factors):
    lines = [
        "// =============================================================================",
        "// SYNWAVE - include/synwave/aac_tables.hpp",
        "// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>",
        "// GPL-3.0-or-later - see LICENSE",
        "// =============================================================================",
        "// Written by tools/derive_aac_tables.py - do not edit. The Huffman code books of ISO/IEC 14496-3 (AAC), established by",
        "// observing a decoder as a black box; no code of another encoder or decoder was read.",
        "#pragma once",
        "",
        "#include <array>",
        "#include <cstdint>",
        "",
        "namespace synwave::encoder::aac::tables {",
        "",
        "struct Code {",
        "    std::uint32_t bits;",
        "    std::uint8_t length;",
        "};",
        "",
    ]

    def emit(name, words):
        lines.append("inline constexpr std::array<Code, %d> %s = {{" % (len(words), name))
        for start in range(0, len(words), 8):
            lines.append("    " + " ".join("{0x%x, %d}," % (int(w, 2), len(w)) for w in words[start:start + 8]))
        lines.append("}};")
        lines.append("")

    emit("kScaleFactor", scale_factors)
    for book in sorted(books):
        emit("kBook%d" % book, books[book])
    lines.append("}  // namespace synwave::encoder::aac::tables")
    return "\n".join(lines) + "\n"


def main():
    books = {}
    for book in sorted(BOOKS):
        books[book] = spectral_book(book)
        print("book %d: %d codewords, longest %d" % (book, len(books[book]), max(map(len, books[book]))), flush=True)
    scale_factors = scale_factor_book(books[1])
    print("scale factor book: %d codewords" % len(scale_factors), flush=True)
    text = header(books, scale_factors)
    target = pathlib.Path(__file__).resolve().parent.parent / "include" / "synwave" / "aac_tables.hpp"
    if "--check" in sys.argv:
        if not target.exists() or target.read_text(encoding="utf-8") != text:
            print("aac_tables.hpp does not match the derived tables")
            return 1
        print("aac_tables.hpp matches")
        return 0
    target.write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
