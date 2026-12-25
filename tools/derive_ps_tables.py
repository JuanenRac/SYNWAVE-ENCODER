#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/derive_ps_tables.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Establishes the parametric stereo Huffman code books that the encoder uses (ISO/IEC 14496-3, the coarse inter-channel
intensity differences and the inter-channel coherence, both along frequency) by observing a decoder as a black box.

Access units with a core of noise, SBR data and parametric stereo data are written bit by bit and decoded by the system's
libfaad2. The level of left against right in a parameter band gives its intensity difference, and their correlation its
coherence. A word is a whole codeword when the value of its band stays the same whatever bits follow it. No source code of any
decoder or encoder is read or used. Each book must be a complete prefix code with every value exactly once. It is a
development tool: nothing of the decoder is linked into or distributed with SYNWAVE.

    python3 tools/derive_ps_tables.py            write include/synwave/ps_tables.hpp
    python3 tools/derive_ps_tables.py --check    fail when the header does not match
"""

import ctypes
import pathlib
import re
import sys

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import derive_aac_tables as aac  # noqa: E402 - the binding of the decoder and the bit helpers
import derive_sbr_tables as sbr  # noqa: E402 - the AudioSpecificConfig and the SBR header

field = aac.field
FRAME = 1920  # output samples of one access unit
BANDS = 10    # parameter bands of the coarsest resolution
AT = 8        # the band whose difference is the codeword that is tried: 8 subbands wide, so its middle is clear of its neighbours
# Inside each parameter band that can be told apart (Hz): the two lowest share one subband of the bank and are not read.
RANGES = [None, None, (425, 700), (800, 1075), (1200, 1800), (1950, 2550), (2700, 3300), (3500, 4700), (6000, 7800), (9000, 14000)]
IID_DB = [-25, -18, -14, -10, -7, -4, -2, 0, 2, 4, 7, 10, 14, 18, 25]
ICC = [1.0, 0.937, 0.84118, 0.60092, 0.36764, 0.0, -0.589, -1.0]
# What follows a word. No tail has the bits "10": left over after the last band, the decoder would read them as the start of
# another parametric stereo block.
TAILS = ("0" * 240, "1" * 240, "0" + "1" * 240, "000" + "1" * 240, "0000000" + "1" * 240)
CORES = 8


def read_table(text, name):
    body = re.search(r"%s = \{\{(.*?)\}\};" % name, text, re.S).group(1)
    return [format(int(code, 16), "0%db" % int(length)) for code, length in re.findall(r"\{0x([0-9a-f]+), (\d+)\}", body)]


def cores():
    """Silent-free mono core frames: random values of code book 1 up to about 5 kHz, one scale factor for all."""
    text = (pathlib.Path(__file__).resolve().parent.parent / "include" / "synwave" / "aac_tables.hpp").read_text(encoding="utf-8")
    book, scale = read_table(text, "kBook1"), read_table(text, "kScaleFactor")
    max_sfb, lines, gain = 35, 396, 151
    out = []
    rng = np.random.default_rng(11)
    for _ in range(CORES):
        bits = "000" + "0000" + field(gain, 8) + "0" + "00" + "0" + field(max_sfb, 6) + "0"
        bits += field(1, 4)  # one section of code book 1
        left = max_sfb
        while left >= 31:
            bits += field(31, 5)
            left -= 31
        bits += field(left, 5)
        bits += scale[60] * max_sfb + "000"
        for _ in range(lines // 4):
            index = 0
            for value in rng.integers(-1, 2, 4):
                index = index * 3 + int(value) + 1
            bits += book[index]
        out.append(bits)
    return out


CORE = cores()


def access_unit(core, ps_bits):
    data = sbr.HEADER + "0"  # no extra data
    data += "00" + field(0, 2) + "1" + "0" + "0" + "00"  # one envelope, coded along frequency, no inverse filtering
    data += field(30, 7) + ENVELOPE_ZERO * 31 + field(20, 5)  # one energy in all 32 bands, near that of the core
    data += "0"  # no added sinusoid
    extension = field(2, 2) + ps_bits  # EXTENSION_ID_PS
    extension += "0" * (-len(extension) % 8)
    count = len(extension) // 8
    data += "1" + (field(count, 4) if count < 15 else field(15, 4) + field(count - 15, 8)) + extension
    payload = "1101" + data
    payload += "0" * (-len(payload) % 8)
    size = len(payload) // 8
    fill = "110" + (field(size, 4) if size < 15 else field(15, 4) + field(size - 14, 8))
    return aac.pack(core + fill + payload + "111")


def decode(ps_bits, frames):
    """Left and right of `frames` frames after the decoder has settled, or None when it refuses a unit."""
    faad = aac.faad
    handle = faad.NeAACDecOpen()
    try:
        config = faad.NeAACDecGetCurrentConfiguration(handle)
        config.contents.outputFormat = aac.FAAD_FMT_FLOAT
        faad.NeAACDecSetConfiguration(handle, config)
        rate, channels = ctypes.c_ulong(), ctypes.c_ubyte()
        if faad.NeAACDecInit2(handle, sbr.ASC, len(sbr.ASC), ctypes.byref(rate), ctypes.byref(channels)) < 0:
            raise RuntimeError("the decoder refuses the configuration")
        units = [access_unit(core, ps_bits) for core in CORE]
        pcm = []
        for n in range(4 + frames):
            info = aac.Info()
            unit = units[n % CORES]
            out = faad.NeAACDecDecode(handle, ctypes.byref(info), unit, len(unit))
            if info.error:
                return None
            if info.samples:
                if info.channels != 2:
                    raise RuntimeError("the decoder gives %d channel(s): it has no parametric stereo" % info.channels)
                raw = np.ctypeslib.as_array(ctypes.cast(out, ctypes.POINTER(ctypes.c_float)), (info.samples,))
                pcm.append(np.array(raw, dtype=np.float64).reshape(-1, 2))
        return np.concatenate(pcm)[-frames * FRAME:]
    finally:
        faad.NeAACDecClose(handle)


def spectra(pcm):
    spectrum = np.fft.rfft(pcm, axis=0)
    return spectrum, np.fft.rfftfreq(len(pcm), 1 / 48000)


def nearest(value, table):
    return int(np.argmin([abs(value - t) for t in table]))


class Book:
    def __init__(self, name, icc):
        self.name = name
        self.icc = icc
        self.steps = len(ICC) - 1 if icc else (len(IID_DB) - 1) // 2
        self.zero = None

    def data(self, words):
        """PS data with a header that enables only this kind of parameter, one envelope along frequency."""
        head = "1" + ("0" + "1" + "000" if self.icc else "1" + "000" + "0") + "0"
        return head + "0" + field(1, 2) + "0" + words

    def values(self, words):
        """The index of each band that can be read (ICC: 0 to 7; IID: -7 to 7), None for the others."""
        # A whole period of the core frames: the spectrum has no leakage between bands.
        pcm = decode(self.data(words), CORES)
        if pcm is None:
            return None
        spectrum, hz = spectra(pcm)
        out = []
        for limits in RANGES:
            if limits is None:
                out.append(None)
                continue
            part = spectrum[(hz >= limits[0]) & (hz < limits[1])]
            left = float(np.sum(np.abs(part[:, 0]) ** 2))
            right = float(np.sum(np.abs(part[:, 1]) ** 2))
            if left + right <= 0:
                return None
            if self.icc:
                out.append(nearest(float(np.real(np.sum(part[:, 0] * np.conj(part[:, 1]))) / np.sqrt(left * right + 1e-30)), ICC))
            else:
                db = 10 * np.log10(max(left, 1e-30) / max(right, 1e-30))
                out.append(nearest(db, IID_DB) - self.steps)
        return out

    def band(self, prefix_words, word):
        """The value of the band of `word`, the same for every tail, or None."""
        seen = set()
        for tail in TAILS:
            values = self.values(prefix_words + word + tail)
            if values is None:
                return None
            seen.add(values[AT])
            if len(seen) > 1:
                return None
        return seen.pop()

    def find_zero(self):
        # The word of the difference 0: repeated, every band keeps the value of no difference.
        for length in range(1, 6):
            for value in range(1 << length):
                word = field(value, length)
                got = self.values(word * BANDS + "0" * 80)
                if got is not None and all(v == 0 for v in got[2:]):
                    self.zero = word
                    return
        raise RuntimeError("%s: no codeword for the difference 0" % self.name)

    def table(self):
        """Words are tried shortest first: the small differences, which the large ones are read with, have the short words."""
        self.find_zero()
        low, high = (0, self.steps) if self.icc else (-self.steps, self.steps)
        found = {}
        level = ["0", "1"]
        waiting = []  # words whose value the decoder clips until there are known words to start further from that end
        length = 1
        while level or waiting:
            if length > 20:
                raise RuntimeError("%s: a word of more than 20 bits" % self.name)
            longer = []
            for word in level:
                first = self.band(self.zero * AT, word)
                if first is None:
                    longer += [word + "0", word + "1"]
                elif word != self.zero and (first <= low or first >= high) and not (self.icc and first == high):
                    waiting.append((word, first <= low))
                else:
                    self.keep(found, first, word)
            still = []
            for word, below in waiting:
                value = self.clipped(found, word, below)
                if value is None:
                    longer += [word + "0", word + "1"]
                elif value is NOT_YET:
                    still.append((word, below))
                else:
                    self.keep(found, value, word)
            if not longer and len(still) == len(waiting) and not level:
                raise RuntimeError("%s: no short words to start from the end of the range" % self.name)
            waiting = still
            level = longer
            length += 1
        span = high - low
        if sorted(found) != list(range(-span, span + 1)):
            raise RuntimeError("%s: the book has %d values from %d to %d" % (self.name, len(found), min(found), max(found)))
        if sum(2.0 ** -len(w) for w in found.values()) != 1.0:
            raise RuntimeError("%s: the code is not complete" % self.name)
        return [found[d] for d in range(-span, span + 1)]

    def keep(self, found, value, word):
        if value in found:
            raise RuntimeError("%s: the difference %d twice (%s, %s)" % (self.name, value, found[value], word))
        found[value] = word

    def clipped(self, found, word, below):
        """The difference of a word that leaves the range from no difference, read again after words that together go towards
        the other end (at most 7). None: it is only the start of a word. NOT_YET: the known words do not go far enough."""
        side = 1 if below else -1
        opening, reached = [], 0
        for step in sorted((v for v in found if v * side > 0), key=abs, reverse=True):
            while abs(reached + step) <= min(self.steps, 7) and len(opening) < 3:
                opening.append(found[step])
                reached += step
        if not opening:
            return NOT_YET
        second = self.band("".join(opening) + self.zero * (AT - len(opening)), word)
        if second is None:
            return None
        low, high = (0, self.steps) if self.icc else (-self.steps, self.steps)
        if second == (low if below else high) and abs(reached) < 7:
            return NOT_YET
        return second - reached


NOT_YET = object()


class PhaseBook:
    """The code book of the inter-channel phase (`which` 0) or of the overall phase (1) differences along frequency: eight
    values, steps of 45 degrees, added modulo eight. With level and coherence parameters of no difference, the first difference
    of the twenty band grid gives every band the same phase, which is read from the two outputs below 420 Hz: left against
    right, and left against the same without phases."""

    def __init__(self, name, which, iid, icc):
        self.name = name
        self.which = which
        self.iid = iid  # the words of no difference of the two other books
        self.icc = icc
        self.zero = None
        self.reference = None

    def data(self, words):
        """PS data with ten level and coherence bands and, when `words` is given, the phase extension with its two runs."""
        head = "1" + "1" + "000" + "1" + "000" + ("0" if words is None else "1")
        body = "0" + field(1, 2) + "0" + self.iid * BANDS + "0" + self.icc * BANDS
        if words is not None:
            extension = "00" + "1" + "0" + words[0] + "0" + words[1] + "0"  # id 0, enabled, both along frequency
            count = (len(extension) + 7) // 8
            extension += "0" * (8 * count - len(extension))
            body += (field(count, 4) if count < 15 else field(15, 4) + field(count - 15, 8)) + extension
        return head + body

    def low(self, words):
        pcm = decode(self.data(words), CORES)
        if pcm is None:
            return None
        spectrum, hz = spectra(pcm)
        return spectrum[(hz >= 90) & (hz < 420)]

    def value(self, words):
        """The phase of the words, 0 to 7, or None when what is decoded is not one phase."""
        out = self.low(words)
        if out is None:
            return None
        left = out[:, 0]
        other = out[:, 1] if self.which == 0 else self.reference[:, 0]
        cross = np.sum(left * np.conj(other))
        alike = abs(cross) / np.sqrt(np.sum(np.abs(left) ** 2) * np.sum(np.abs(other) ** 2) + 1e-30)
        steps = float(np.angle(cross)) / (np.pi / 4)
        if alike < 0.985 or abs(steps - round(steps)) > 0.1:
            return None
        return int(round(steps)) % 8

    def pair(self, word, zero):
        """The two runs of five differences with `word` first in the run of this book and nothing else."""
        nothing, mine = "1" * 5, word + zero * 4
        return (mine, nothing) if self.which == 0 else (nothing, mine)

    def table(self):
        self.reference = self.low(None)
        self.zero = "1"  # one bit, checked below as the value 0 of the book
        found, words = {}, [""]
        for _ in range(8):
            longer = []
            for word in (w + bit for w in words for bit in "01"):
                value = self.value(self.pair(word, self.zero))
                if value is None or value in found:
                    longer.append(word)
                else:
                    found[value] = word
            words = longer
            if len(found) == 8:
                break
            if len(words) > 24:
                break
        if sorted(found) != list(range(8)) or found[0] != self.zero:
            raise RuntimeError("%s: %s" % (self.name, found))
        if sum(2.0 ** -len(w) for w in found.values()) != 1.0:
            raise RuntimeError("%s: the code is not complete" % self.name)
        return [found[d] for d in range(8)]


def find_envelope_zero():
    text = (pathlib.Path(__file__).resolve().parent.parent / "include" / "synwave" / "sbr_tables.hpp").read_text(encoding="utf-8")
    return read_table(text, "kEnvelopeFine")[60]


ENVELOPE_ZERO = find_envelope_zero()


def header(books):
    lines = [
        "// =============================================================================",
        "// SYNWAVE - include/synwave/ps_tables.hpp",
        "// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>",
        "// GPL-3.0-or-later - see LICENSE",
        "// =============================================================================",
        "// Written by tools/derive_ps_tables.py - do not edit. Parametric stereo Huffman code books of ISO/IEC 14496-3",
        "// (coarse intensity differences, coherence and the two phases, all along frequency), established by observing a decoder as a black box; no",
        "// code of another encoder or decoder was read.",
        "#pragma once",
        "",
        "#include <array>",
        "",
        '#include "synwave/aac_tables.hpp"',
        "",
        "namespace synwave::encoder::ps::tables {",
        "",
        "using synwave::encoder::aac::tables::Code;",
        "",
    ]
    for name, words in books:
        lines.append("inline constexpr std::array<Code, %d> %s = {{" % (len(words), name))
        for start in range(0, len(words), 8):
            lines.append("    " + " ".join("{0x%x, %d}," % (int(w, 2), len(w)) for w in words[start:start + 8]))
        lines.append("}};")
        lines.append("")
    lines.append("}  // namespace synwave::encoder::ps::tables")
    return "\n".join(lines) + "\n"


def main():
    books = []
    for name, icc in (("kIidCoarse", False), ("kIcc", True)):
        words = Book(name, icc).table()
        books.append((name, words))
        print("%s: %d codewords, longest %d" % (name, len(words), max(map(len, words))), flush=True)
    for name, which in (("kIpd", 0), ("kOpd", 1)):
        words = PhaseBook(name, which, books[0][1][14], books[1][1][7]).table()
        books.append((name, words))
        print("%s: %d codewords, longest %d" % (name, len(words), max(map(len, words))), flush=True)
    text = header(books)
    target = pathlib.Path(__file__).resolve().parent.parent / "include" / "synwave" / "ps_tables.hpp"
    if "--check" in sys.argv:
        if not target.exists() or target.read_text(encoding="utf-8") != text:
            print("ps_tables.hpp does not match the derived tables")
            return 1
        print("ps_tables.hpp matches")
        return 0
    target.write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
