#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/derive_sbr_tables.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Establishes the SBR Huffman code books that the encoder uses (ISO/IEC 14496-3, envelope and noise deltas along
frequency, level and balance) by observing a decoder as a black box.

Access units with an empty core and SBR data are written bit by bit and decoded by the system's libfaad2. A sinusoid is asked
for in the high bands: its amplitude is the square root of the envelope value of the band, so the difference between two bands
of the output is the value of the codeword between them. No source code of any decoder or encoder is read or used. Each book
must be a complete prefix code with every value exactly once. It is a development tool: nothing of the decoder is linked into
or distributed with SYNWAVE.

    python3 tools/derive_sbr_tables.py            write include/synwave/sbr_tables.hpp
    python3 tools/derive_sbr_tables.py --check    fail when the header does not match
"""

import ctypes
import math
import pathlib
import sys

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import derive_aac_tables as aac  # noqa: E402 - the binding of the decoder, the bit helpers and the tree walk

field = aac.field

# AudioSpecificConfig: AAC LC at 24 kHz, one channel, 960 samples, with SBR to 48 kHz.
ASC = aac.pack(field(2, 5) + field(6, 4) + field(1, 4) + "100" + field(0x2B7, 11) + field(5, 5) + "1" + field(3, 4))

# start_freq 5, stop_freq 9, freq_scale 0 without alter_scale: one band for each of the subbands 13 to 44.
FIRST_BAND = 13
BANDS = 32
# amp_res, start, stop, xover, reserved, header_extra_1, header_extra_2; freq_scale 0, no alter_scale, one noise band;
# one limiter band, limiter off, interpolation, no smoothing
HEADER = "1" + "1" + field(5, 4) + field(9, 4) + "000" + "00" + "1" + "1" + "00" + "0" + "00" + "00" + "11" + "1" + "1"
# Which bands get a sinusoid: none before the codeword that is tried (a loud one would cover the quiet ones), then an irregular pattern, so a shifted read is noticed.
PATTERN = "0001" + "1101001110101101" + "110111101011"
AT = 3  # the band whose difference is the codeword that is tried; the ones before it keep the first value
QUIET_NOISE = field(30, 5)
SAMPLES = 5120  # a whole number of periods of every sinusoid the decoder adds


def access_unit(sbr_data):
    core = "000" + "0000" + field(0, 8) + "0" + "00" + "0" + field(0, 6) + "0" + "000"  # silence
    payload = "1101" + sbr_data  # EXT_SBR_DATA
    payload += "0" * (-len(payload) % 8)
    count = len(payload) // 8
    fill = "110" + (field(count, 4) if count < 15 else field(15, 4) + field(count - 14, 8))
    return aac.pack(core + fill + payload + "111")


def decode(unit, config_bytes=ASC, sides=1):
    """The amplitude in each of the 64 subbands of the output (of each side for `sides` 2), or None when the decoder refuses
    the unit."""
    faad = aac.faad
    handle = faad.NeAACDecOpen()
    try:
        config = faad.NeAACDecGetCurrentConfiguration(handle)
        config.contents.outputFormat = aac.FAAD_FMT_FLOAT
        faad.NeAACDecSetConfiguration(handle, config)
        rate, channels = ctypes.c_ulong(), ctypes.c_ubyte()
        if faad.NeAACDecInit2(handle, config_bytes, len(config_bytes), ctypes.byref(rate), ctypes.byref(channels)) < 0:
            raise RuntimeError("the decoder refuses the configuration")
        pcm = []
        for _ in range(5):
            info = aac.Info()
            out = faad.NeAACDecDecode(handle, ctypes.byref(info), unit, len(unit))
            if info.error:
                return None
            if info.samples:
                raw = np.ctypeslib.as_array(ctypes.cast(out, ctypes.POINTER(ctypes.c_float)), (info.samples,))
                pcm.append(np.array(raw, dtype=np.float64).reshape(-1, info.channels))
        if not pcm:
            return None
        y = np.concatenate(pcm)[-SAMPLES:]
        if len(y) < SAMPLES or y.shape[1] < sides:
            return None
        out = []
        for side in range(sides):
            power = np.abs(np.fft.rfft(y[:, side]) * 2 / SAMPLES) ** 2
            # A sinusoid of the decoder repeats every 256 samples: only those bins are read, which leaves the noise out.
            step = SAMPLES // 256
            out.append(np.sqrt(np.array([power[(2 * m) * step] + power[(2 * m + 1) * step] for m in range(64)])))
        return out[0] if sides == 1 else out
    finally:
        faad.NeAACDecClose(handle)


class Book:
    """One envelope code book: `resolution` steps to a factor of two in energy."""

    def __init__(self, resolution, start_bits, largest):
        self.resolution = resolution
        self.start_bits = start_bits
        self.largest = largest
        self.zero = None

    def unit(self, first, rest):
        """An access unit whose envelopes have `first` as the difference of band AT and `rest` for all other bands."""
        start = (1 << (self.start_bits - 1))
        envelope = field(start, self.start_bits) + rest * (AT - 1) + first + rest * (BANDS - 1 - AT)
        envelopes = 1 if self.resolution == 2 else 2
        data = HEADER + "0"  # no extra data
        data += "00" + field(envelopes // 2, 2) + "1"  # FIXFIX, number of envelopes, high frequency resolution
        data += "0" * envelopes + "0" * envelopes  # envelopes and noise floors are coded along frequency
        data += "00"  # no inverse filtering
        data += envelope * envelopes + QUIET_NOISE * envelopes
        data += "1" + PATTERN + "0"
        return access_unit(data)

    def steps(self, amplitudes):
        """The difference that the envelope of bands AT and up has to the first value sent, or None when the output is not such
        an envelope."""
        if amplitudes is None:
            return None
        bands = amplitudes[FIRST_BAND:FIRST_BAND + BANDS]
        # A sinusoid of the envelope value v has the amplitude sqrt(2 * 64 * 2 ** (v / resolution)) / 64 at full scale 32768.
        start = math.sqrt(2.0 * 64.0 * 2.0 ** ((1 << (self.start_bits - 1)) / self.resolution)) / 64.0 / 32768.0
        out = None
        # Band AT must agree with the rest: a word that is not a whole codeword changes what is read after it.
        with_sinusoid = [bands[i] for i in range(AT, BANDS) if PATTERN[i] == "1"]
        loudest = float(np.median(with_sinusoid))
        if loudest <= 0 or max(abs(v / loudest - 1.0) for v in with_sinusoid) > 0.06:
            return None
        best = 1.0
        for difference in range(-2 * self.largest, 2 * self.largest + 1):
            ratio = 2.0 ** (difference / self.resolution)
            # The decoder makes up for the bands without a sinusoid: one factor, at most 1.584, for the whole envelope.
            sines = PATTERN[:AT].count("1") + PATTERN[AT:].count("1") * ratio
            boost = min(math.sqrt((AT + (BANDS - AT) * ratio) / sines), 1.584893)
            error = abs(2 * self.resolution * math.log2(loudest / (start * boost * math.sqrt(ratio))))
            if error < min(best, 0.2):
                best, out = error, difference
        if out is None:
            return None
        # A band that got no sinusoid, between two without one, must stay well below the ones that did.
        loud = start * 2.0 ** (out / (2 * self.resolution))
        if any(PATTERN[i - 1:i + 2] == "000" and bands[i] > 0.25 * loud for i in range(5, BANDS - 1)):
            return None
        return out

    def find_zero(self):
        """The codeword of the difference 0: the shortest word that, repeated, keeps every band level."""
        for length in range(1, 8):
            for value in range(1 << length):
                word = field(value, length)
                if self.steps(decode(self.unit(word, word))) == 0:
                    self.zero = word
                    return
        raise RuntimeError("no codeword for the difference 0")

    def table(self):
        self.find_zero()

        def find(word):
            return self.steps(decode(self.unit(word, self.zero)))

        table = aac.walk(find, 20)
        if sorted(table) != list(range(-self.largest, self.largest + 1)):
            raise RuntimeError("the book has %d values from %d to %d" % (len(table), min(table), max(table)))
        return [table[d] for d in range(-self.largest, self.largest + 1)]


# AudioSpecificConfig of the same with two channels, and the silent channel pair that the coupled SBR data goes with.
ASC_PAIR = aac.pack(field(2, 5) + field(6, 4) + field(2, 4) + "100" + field(0x2B7, 11) + field(5, 5) + "1" + field(3, 4))
CHANNEL_OF_SILENCE = field(0, 8) + "0" + "00" + "0" + field(0, 6) + "0" + "000"
REFERENCE = "01" + PATTERN[2:]  # a sinusoid before the codeword that is tried, to compare the others with


class BalanceBook(Book):
    """One code book of the balance of a coupled pair. `resolution` 2 is the book of 1.5 dB steps and 1 that of 3 dB; a step of
    the balance is one factor of two, or two, in the energy of left over right. Only the differences that a balance kept
    within `largest` of the middle needs are looked for."""

    def __init__(self, resolution, largest, level_zero, level_value):
        super().__init__(resolution, 6 if resolution == 2 else 5, largest)
        self.level_zero = level_zero    # the codeword of no difference of the level book
        self.level_value = level_value  # the level that is sent, loud enough to be read

    def unit(self, first, rest):
        envelopes = 1 if self.resolution == 2 else 2
        middle = 12 if self.resolution == 2 else 6  # left and right alike
        level = field(self.level_value, 7 if self.resolution == 2 else 6) + self.level_zero * (BANDS - 1)
        balance = field(middle, self.start_bits) + rest * (AT - 1) + first + rest * (BANDS - 1 - AT)
        data = HEADER + "0" + "1"  # no extra data, coupled
        data += "00" + field(envelopes // 2, 2) + "1"  # one grid for both
        data += ("0" * envelopes + "0" * envelopes) * 2  # everything along frequency
        data += "00"  # no inverse filtering
        data += level * envelopes + QUIET_NOISE * envelopes
        data += balance * envelopes + field(12 if self.resolution == 2 else 6, 5) * envelopes
        data += ("1" + REFERENCE) * 2 + "0"
        core = "001" + "0000" + "0" + CHANNEL_OF_SILENCE * 2
        payload = "1101" + data
        payload += "0" * (-len(payload) % 8)
        count = len(payload) // 8
        fill = "110" + (field(count, 4) if count < 15 else field(15, 4) + field(count - 14, 8))
        return aac.pack(core + fill + payload + "111")

    def steps(self, amplitudes):
        if amplitudes is None:
            return None
        left, right = (side[FIRST_BAND:FIRST_BAND + BANDS] for side in amplitudes)
        if min(left[1], right[1]) <= 0:
            return None
        ratios = [left[i] / right[i] for i in range(AT, BANDS) if REFERENCE[i] == "1" and right[i] > 0 and left[i] > 0]
        if len(ratios) != REFERENCE[AT:].count("1"):
            return None
        middle = float(np.median(ratios))
        if max(abs(v / middle - 1.0) for v in ratios) > 0.06:
            return None
        # A step is a factor of two (four with 3 dB) in energy, so of its square root (two) in amplitude.
        value = 2.0 * math.log2(middle / (left[1] / right[1])) / (1 if self.resolution == 2 else 2)
        if abs(value - round(value)) > 0.2 or abs(round(value)) > self.largest:
            return None
        return int(round(value))

    def table(self):
        found = {}
        words = [""]
        for _ in range(20):
            longer = []
            for word in (w + bit for w in words for bit in "01"):
                value = self.steps(decode_pair(self.unit(word, self.zero or word)))
                if self.zero is None:
                    if value == 0:
                        self.zero = word
                        return self.table()
                    longer.append(word)
                elif value is None or value in found:
                    longer.append(word)
                else:
                    found[value] = word
            if len(found) == 2 * self.largest + 1:
                return [found[d] for d in range(-self.largest, self.largest + 1)]
            words = longer
            if len(words) > 512:
                raise RuntimeError("the book does not close: %d values found" % len(found))
        raise RuntimeError("the book has only %d values" % len(found))


def decode_pair(unit):
    """The amplitude in each subband of the two channels, or None when the decoder refuses the unit."""
    return decode(unit, ASC_PAIR, 2)


def header(books):
    lines = [
        "// =============================================================================",
        "// SYNWAVE - include/synwave/sbr_tables.hpp",
        "// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>",
        "// GPL-3.0-or-later - see LICENSE",
        "// =============================================================================",
        "// Written by tools/derive_sbr_tables.py - do not edit. SBR Huffman code books of ISO/IEC 14496-3 (envelope and noise",
        "// differences along frequency, and those of the balance of a coupled pair up to the largest one that the encoder",
        "// sends), established by observing a decoder as a black box; no code of another encoder or decoder was read.",
        "#pragma once",
        "",
        "#include <array>",
        "",
        '#include "synwave/aac_tables.hpp"',
        "",
        "namespace synwave::encoder::sbr::tables {",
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
    lines.append("}  // namespace synwave::encoder::sbr::tables")
    return "\n".join(lines) + "\n"


def main():
    books = []
    # name, steps to a factor of two, bits of the first value, largest difference
    for name, resolution, start_bits, largest in (("kEnvelopeFine", 2, 7, 60), ("kEnvelopeCoarse", 1, 6, 31)):
        book = Book(resolution, start_bits, largest)
        words = book.table()
        books.append((name, words))
        print("%s: %d codewords, longest %d" % (name, len(words), max(map(len, words))), flush=True)
    # The two balance books of a coupled pair: name, steps, largest difference that the encoder sends.
    for name, resolution, largest, level in (("kBalanceFine", 2, 12, 0), ("kBalanceCoarse", 1, 6, 1)):
        zero = books[level][1][(60, 31)[level]]
        book = BalanceBook(resolution, largest, zero, 64 if resolution == 2 else 32)
        words = book.table()
        books.append((name, words))
        print("%s: %d codewords, longest %d" % (name, len(words), max(map(len, words))), flush=True)
    text = header(books)
    target = pathlib.Path(__file__).resolve().parent.parent / "include" / "synwave" / "sbr_tables.hpp"
    if "--check" in sys.argv:
        if not target.exists() or target.read_text(encoding="utf-8") != text:
            print("sbr_tables.hpp does not match the derived tables")
            return 1
        print("sbr_tables.hpp matches")
        return 0
    target.write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
