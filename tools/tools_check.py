#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/tools_check.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""The further coding tools of the AAC and HE-AAC encoder against a decoder that is not ours.

Test signals are coded by synwave-aacenc with each tool off and on, and decoded by the system's libfaad2. Each tool has to do
in the decoded audio what it is for: TNS keeps the noise before an attack down, the added sinusoid brings back a tone of the
high band, the time grid puts the attack of the high band closer to the source, and coupling keeps the level of each side.
Objective figures, not a listening test. Usage: python3 tools/tools_check.py build/synwave-aacenc [--report FILE]
"""

import argparse
import ctypes
import pathlib
import subprocess
import sys
import tempfile

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import derive_aac_tables as aac  # noqa: E402 - the binding of the decoder and the bit helpers
import mode_check  # noqa: E402 - the access units of a super frame, with and without SBR
import sbr_check  # noqa: E402 - the access units of the super frames and the HE-AAC decoder

field = aac.field
RATE = 48000


def decode_lc(units, channels):
    """AAC LC of 960 samples at 48 kHz."""
    config_bytes = aac.pack(field(2, 5) + field(3, 4) + field(channels, 4) + "100")
    faad = aac.faad
    handle = faad.NeAACDecOpen()
    try:
        config = faad.NeAACDecGetCurrentConfiguration(handle)
        config.contents.outputFormat = aac.FAAD_FMT_FLOAT
        faad.NeAACDecSetConfiguration(handle, config)
        rate, out_channels = ctypes.c_ulong(), ctypes.c_ubyte()
        if faad.NeAACDecInit2(handle, config_bytes, len(config_bytes), ctypes.byref(rate), ctypes.byref(out_channels)) < 0:
            raise RuntimeError("the decoder refuses the configuration")
        pcm = []
        for unit in units:
            info = aac.Info()
            out = faad.NeAACDecDecode(handle, ctypes.byref(info), unit, len(unit))
            if info.error:
                raise RuntimeError("the decoder refuses an access unit: %d" % info.error)
            if info.samples:
                raw = np.ctypeslib.as_array(ctypes.cast(out, ctypes.POINTER(ctypes.c_float)), (info.samples,))
                pcm.append(np.array(raw, dtype=np.float64).reshape(-1, info.channels))
        return np.concatenate(pcm)[:, :channels]
    finally:
        faad.NeAACDecClose(handle)


def code(encoder, audio, bitrate, sbr, tools, folder):
    """The decoded audio and how many times faster than real time the coding was."""
    channels = audio.shape[1]
    (folder / "in.raw").write_bytes((np.clip(audio, -1, 1) * 32767).astype("<i2").tobytes())
    command = [encoder, "--bitrate", str(bitrate), "--channels", str(channels), "--in", str(folder / "in.raw"),
               "--out", str(folder / "out.dabp")]
    if sbr:
        command += ["--sbr", "on"]
    for tool in tools:
        command += ["--" + tool, "on"]
    out = subprocess.run(command, check=True, capture_output=True, text=True).stdout
    speed = float(out.split("realtime_factor=")[1])
    units = mode_check.super_frames((folder / "out.dabp").read_bytes(), bitrate)[1]
    return (sbr_check.decode(units, channels) if sbr else decode_lc(units, channels)), speed


def align(original, decoded):
    """Both cut to the same span, with the delay of the codec taken out."""
    delay = sbr_check.delay_of(original[:RATE * 2, 0], decoded[:RATE * 2 + 8000, 0])
    length = min(len(original), len(decoded) - delay)
    return original[:length], decoded[delay:delay + length]


def bursts(seconds, level=0.5, every=0.37):
    """Sharp bursts of noise, dying away in a few milliseconds, over a quiet steady tone."""
    rng = np.random.default_rng(5)
    n = int(seconds * RATE)
    x = 0.003 * np.sin(2 * np.pi * 300 * np.arange(n) / RATE)
    onsets = []
    at = int(0.25 * RATE)
    while at + 2400 < n:
        x[at:at + 2400] += level * rng.standard_normal(2400) * np.exp(-np.arange(2400) / 300.0) * 0.6
        onsets.append(at)
        at += int(every * RATE)
    return x, onsets


def pre_echo(original, decoded, onsets):
    """The energy of the error in the 5 to 0.5 ms before each attack, dB, mean over the attacks."""
    values = []
    for at in onsets:
        a, b = original[at - 240:at - 24], decoded[at - 240:at - 24]
        if len(b) == 216:
            values.append(10 * np.log10(np.mean((a - b) ** 2) + 1e-12))
    return float(np.mean(values))


def distance(a, b, low=50, high=15000):
    """Log spectral distance in dB over frames of 21 ms, where the source is audible."""
    window = np.hanning(1024)[:, None]
    out = []
    for start in range(0, len(a) - 1024, 512):
        pa = np.abs(np.fft.rfft(a[start:start + 1024] * window, axis=0)) ** 2
        pb = np.abs(np.fft.rfft(b[start:start + 1024] * window, axis=0)) ** 2
        i, j = int(low * 1024 / RATE), int(high * 1024 / RATE)
        if pa[i:j].sum() > 1e-2:
            out.append(np.sqrt(np.mean((10 * np.log10((pa[i:j] + 1e-4) / (pb[i:j] + 1e-4))) ** 2)))
    return float(np.mean(out))


def band_energy(x, low, high):
    spectrum = np.abs(np.fft.rfft(x)) ** 2
    hz = np.fft.rfftfreq(len(x), 1 / RATE)
    return float(spectrum[(hz >= low) & (hz < high)].sum())


def check_tns(encoder, folder, rows, failures):
    x, onsets = bursts(8.0)
    audio = np.stack([x, x], 1)
    for bitrate, sbr in ((96, False), (128, False), (64, True)):
        result = {}
        for tools in ((), ("tns",)):
            decoded, speed = code(encoder, audio, bitrate, sbr, tools, folder)
            a, b = align(audio, decoded)
            result[tools] = (pre_echo(a[:, 0], b[:, 0], [o for o in onsets if o < len(a) - 240]), distance(a, b), speed)
        off, on = result[()], result[("tns",)]
        rows.append("| tns, %s %d | pre-echo %.1f dB, distance %.2f | pre-echo %.1f dB, distance %.2f | %.0f / %.0f |"
                    % ("HE-AAC" if sbr else "AAC LC", bitrate, off[0], off[1], on[0], on[1], off[2], on[2]))
        if on[1] > off[1] + 1.0:
            failures.append("tns %d: the decoded audio is further from the source (%.2f, %.2f without)" % (bitrate, on[1], off[1]))


def check_harmonics(encoder, folder, rows, failures):
    rng = np.random.default_rng(7)
    n = RATE * 6
    # Noise up to 6 kHz and one steady tone high above it.
    spectrum = np.fft.rfft(rng.standard_normal(n))
    spectrum[np.fft.rfftfreq(n, 1 / RATE) > 6000] = 0
    low = np.fft.irfft(spectrum, n)
    hz = 11060.0
    x = 0.08 * low / np.std(low) + 0.1 * np.sin(2 * np.pi * hz * np.arange(n) / RATE)
    audio = np.stack([x, x], 1)
    for bitrate in (48, 64):
        result = {}
        for tools in ((), ("sbr-harmonics",)):
            decoded, speed = code(encoder, audio, bitrate, True, tools, folder)
            y = decoded[RATE:RATE * 5, 0]
            near = band_energy(y, 10000, 12500)
            # The part of the high band around the tone that lies in one narrow line.
            spectrum = np.abs(np.fft.rfft(y * np.hanning(len(y)))) ** 2
            f = np.fft.rfftfreq(len(y), 1 / RATE)
            area = (f >= 10000) & (f < 12500)
            top = int(np.argmax(np.where(area, spectrum, 0)))
            line = spectrum[top - 4:top + 5].sum() / spectrum[area].sum()
            level = 10 * np.log10(near / band_energy(x[RATE:RATE * 5], 10000, 12500))
            result[tools] = (line, level, float(f[top]), speed)
        off, on = result[()], result[("sbr-harmonics",)]
        rows.append("| sbr-harmonics, %d | in one line %.2f, level %+.1f dB | in one line %.2f at %.0f Hz, level %+.1f dB | %.0f / %.0f |"
                    % (bitrate, off[0], off[1], on[0], on[2], on[1], off[3], on[3]))
        if on[0] < max(0.8, off[0]) or abs(on[2] - hz) > 400 or abs(on[1]) > 4.0:
            failures.append("sbr-harmonics %d: the tone does not come back (%.2f, %.0f Hz, %+.1f dB)" % (bitrate, on[0], on[2], on[1]))


def high_envelope_error(a, b, onsets, crossover):
    """Mean error in dB of the level of the high band in slots of 2.7 ms around the attacks."""
    errors = []
    for at in onsets:
        for start in range(at - 1280, at + 1280, 128):
            if start < 0 or start + 128 > len(a):
                continue
            x = band_energy(sbr_check.band_pass(a[max(start - 64, 0):start + 192], crossover, 15000), crossover, 15000)
            y = band_energy(sbr_check.band_pass(b[max(start - 64, 0):start + 192], crossover, 15000), crossover, 15000)
            errors.append(abs(10 * np.log10((y + 1e-2) / (x + 1e-2))))
    return float(np.mean(errors))


def check_transients(encoder, folder, rows, failures):
    x, onsets = bursts(8.0, level=0.6, every=0.3137)
    audio = np.stack([x, x], 1)
    for bitrate in (48, 64):
        result = {}
        for tools in ((), ("sbr-transients",)):
            decoded, speed = code(encoder, audio, bitrate, True, tools, folder)
            a, b = align(audio, decoded)
            inside = [o for o in onsets if o + 1400 < len(a)]
            result[tools] = (high_envelope_error(a[:, 0], b[:, 0], inside, 7500), distance(a, b), speed)
        off, on = result[()], result[("sbr-transients",)]
        rows.append("| sbr-transients, %d | high band around attacks %.2f dB, distance %.2f | %.2f dB, distance %.2f | %.0f / %.0f |"
                    % (bitrate, off[0], off[1], on[0], on[1], off[2], on[2]))
        if on[0] > off[0]:
            failures.append("sbr-transients %d: the attack is not closer (%.2f dB, %.2f without)" % (bitrate, on[0], off[0]))


def check_coupling(encoder, folder, rows, failures):
    for name, signal in sbr_check.signals().items():
        # The same programme with the right side 9 dB under the left one.
        audio = np.stack([signal[:, 0], 0.35 * signal[:, 1]], 1)
        if name == "tones":
            continue
        for bitrate, crossover, top in ((48, 6750, 16875), (64, 7500, 15375)):
            result = {}
            for tools in ((), ("sbr-coupling",)):
                decoded, speed = code(encoder, audio, bitrate, True, tools, folder)
                a, b = align(audio, decoded)
                sides = [10 * np.log10((band_energy(b[:, c], crossover + 200, top) + 1e-9) /
                                       (band_energy(a[:, c], crossover + 200, top) + 1e-9)) for c in (0, 1)]
                result[tools] = (sides, distance(a, b), speed)
            off, on = result[()], result[("sbr-coupling",)]
            rows.append("| sbr-coupling, %s %d | high band %+.1f / %+.1f dB, distance %.2f | %+.1f / %+.1f dB, distance %.2f | %.0f / %.0f |"
                        % (name, bitrate, off[0][0], off[0][1], off[1], on[0][0], on[0][1], on[1], off[2], on[2]))
            for side in (0, 1):
                if abs(on[0][side] - off[0][side]) > 2.5:
                    failures.append("sbr-coupling %s %d: the level of side %d is off (%+.1f dB, %+.1f without)"
                                    % (name, bitrate, side, on[0][side], off[0][side]))


def check_phase(encoder, folder, rows, failures):
    """A tone on both sides, the right one a quarter of a turn behind: the decoded sides keep that angle only with phases."""
    n = RATE * 5
    t = np.arange(n) / RATE
    for hz in (300.0, 900.0):
        audio = np.stack([0.3 * np.sin(2 * np.pi * hz * t), 0.3 * np.sin(2 * np.pi * hz * t - np.pi / 2)], 1)
        for bitrate in (32, 48):
            result = {}
            for tools in ((), ("ps-phase",)):
                decoded, speed = code(encoder, audio, bitrate, True, ("ps",) + tools, folder)
                y = decoded[RATE:RATE * 4]
                window = np.hanning(len(y))
                wave = np.exp(-2j * np.pi * hz * np.arange(len(y)) / RATE) * window
                left, right = np.sum(y[:, 0] * wave), np.sum(y[:, 1] * wave)
                angle = float(np.degrees(np.angle(left * np.conj(right))))
                together = np.sum(y[:, 0] * y[:, 1]) / np.sqrt(np.sum(y[:, 0] ** 2) * np.sum(y[:, 1] ** 2) + 1e-30)
                result[tools] = (angle, float(together), speed)
            off, on = result[()], result[("ps-phase",)]
            rows.append("| ps-phase, %.0f Hz %d | angle %.0f, correlation %.2f | angle %.0f, correlation %.2f | %.0f / %.0f |"
                        % (hz, bitrate, off[0], off[1], on[0], on[1], off[2], on[2]))
            if abs(on[0] - 90) > 30 or abs(on[1]) > 0.5:
                failures.append("ps-phase %.0f Hz %d: the angle between the sides is %.0f degrees" % (hz, bitrate, on[0]))


def check_header_once(encoder, folder, rows, failures):
    """The headers in the first access unit only: the decoder keeps them, and nothing gets worse."""
    x, _ = bursts(3.0)
    stereo = np.stack([x, 0.6 * np.roll(x, 3000)], 1)
    for label, bitrate, tools in (("headers once, HE-AAC", 48, ()), ("headers once, HE-AAC v2", 32, ("ps",))):
        got = []
        for extra in ((), ("sbr-header-once",)):
            decoded, speed = code(encoder, stereo, bitrate, True, tools + extra, folder)
            got.append((distance(*align(stereo, decoded)), speed))
        rows.append("| %s, %d | %.2f dB | %.2f dB | %.0f / %.0f |" % (label, bitrate, got[0][0], got[1][0], got[0][1], got[1][1]))
        if got[1][0] > got[0][0] + 0.3:
            failures.append("%s: %.2f dB with the headers once, %.2f without" % (label, got[1][0], got[0][0]))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("encoder")
    parser.add_argument("--report")
    args = parser.parse_args()
    rows = ["| tool, kbit/s | off | on | x real time off / on |", "|---|---|---|---|"]
    failures = []
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        for check in (check_tns, check_harmonics, check_transients, check_coupling, check_phase, check_header_once):
            check(args.encoder, folder, rows, failures)
        # All of them together must decode at every rate.
        x, _ = bursts(2.0)
        for bitrate in (24, 32, 48, 80):
            code(args.encoder, np.stack([x, 0.5 * x], 1), bitrate, True,
                 ("tns", "sbr-harmonics", "sbr-transients", "sbr-coupling"), folder)
            code(args.encoder, np.stack([x, 0.5 * x], 1), bitrate, True, ("tns", "sbr-harmonics", "sbr-transients", "ps", "ps-phase"),
                 folder)
    text = "\n".join(rows) + "\n"
    print(text)
    if args.report:
        pathlib.Path(args.report).write_text(text, encoding="utf-8")
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
