#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/sbr_check.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Checks the HE-AAC (SBR) output of the encoder against a decoder that is not ours, and measures it.

Test signals are generated, coded by synwave-aacenc --sbr on into DAB+ super frames, and their access units decoded by the
system's libfaad2 (the decoder that dablin uses). Below the crossover the waveform is compared (segmental signal to noise
ratio); above it, where SBR gives only the shape of the spectrum, the energy in bands of 750 Hz over windows of 40 ms is
compared, and a short burst has to come back at the same time in both halves. These are objective figures, not a listening
test. Usage: python3 tools/sbr_check.py build/synwave-aacenc [--report FILE]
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

RATE = 48000


def access_units(data, bitrate):
    """The access units of the DAB+ super frames of `data` (three to a super frame: 48 kHz with SBR)."""
    s = bitrate // 8
    out = []
    for at in range(0, len(data) - 120 * s + 1, 120 * s):
        frame = data[at:at + 120 * s]
        bits = "".join(format(b, "08b") for b in frame[:6])
        starts = [6, int(bits[24:36], 2), int(bits[36:48], 2), 110 * s]
        out += [frame[starts[i]:starts[i + 1] - 2] for i in range(3)]
    return out


def configuration(channels):
    f = aac.field
    return aac.pack(f(2, 5) + f(6, 4) + f(channels, 4) + "100" + f(0x2B7, 11) + f(5, 5) + "1" + f(3, 4))


def decode(units, channels):
    """The PCM of the access units, as many channels as were coded, full scale 1."""
    faad = aac.faad
    handle = faad.NeAACDecOpen()
    try:
        config = faad.NeAACDecGetCurrentConfiguration(handle)
        config.contents.outputFormat = aac.FAAD_FMT_FLOAT
        faad.NeAACDecSetConfiguration(handle, config)
        rate, count = ctypes.c_ulong(), ctypes.c_ubyte()
        asc = configuration(channels)
        if faad.NeAACDecInit2(handle, asc, len(asc), ctypes.byref(rate), ctypes.byref(count)) < 0:
            raise RuntimeError("the decoder refuses the configuration")
        pcm = []
        for index, unit in enumerate(units):
            info = aac.Info()
            out = faad.NeAACDecDecode(handle, ctypes.byref(info), unit, len(unit))
            if info.error:
                raise RuntimeError("the decoder refuses access unit %d: error %d" % (index, info.error))
            if info.samples:
                raw = np.ctypeslib.as_array(ctypes.cast(out, ctypes.POINTER(ctypes.c_float)), (info.samples,))
                pcm.append(np.array(raw, dtype=np.float64).reshape(-1, info.channels)[:, :channels])
        if rate.value != RATE:
            raise RuntimeError("the decoder gives %d samples per second: it saw no SBR" % rate.value)
        return np.concatenate(pcm)
    finally:
        faad.NeAACDecClose(handle)


def code(encoder, audio, bitrate, folder):
    channels = audio.shape[1]
    np.clip(np.round(audio * 32767), -32768, 32767).astype("<i2").tofile(folder / "in.raw")
    out = subprocess.run([encoder, "--sbr", "on", "--bitrate", str(bitrate), "--channels", str(channels), "--in",
                          str(folder / "in.raw"), "--out", str(folder / "out.dabp")],
                         capture_output=True, text=True, check=True).stdout
    speed = float(out.split("realtime_factor=")[1])
    return decode(access_units((folder / "out.dabp").read_bytes(), bitrate), channels), speed


def band_pass(x, low, high):
    spectrum = np.fft.rfft(x, axis=0)
    f = np.fft.rfftfreq(len(x), 1 / RATE)
    spectrum[(f < low) | (f >= high)] = 0
    return np.fft.irfft(spectrum, len(x), axis=0)


def delay_of(a, b, most=8000):
    """The samples by which b is later than a."""
    size = 1 << int(np.ceil(np.log2(len(a) + len(b))))
    cross = np.fft.irfft(np.conj(np.fft.rfft(a, size)) * np.fft.rfft(b, size), size)
    return int(np.argmax(cross[:most]))


def envelope(x):
    return np.convolve(x * x, np.ones(128) / 128, "same")


def signals(seconds=8.0):
    n = int(RATE * seconds)
    t = np.arange(n) / RATE
    rng = np.random.default_rng(1)
    white = rng.standard_normal(n)
    spectrum = np.fft.rfft(white)
    spectrum /= np.sqrt(np.maximum(np.fft.rfftfreq(n, 1 / RATE), 20.0))
    pink = np.fft.irfft(spectrum, n)
    pink *= 0.12 / np.std(pink)
    voice = np.zeros(n)
    phase = 2 * np.pi * np.cumsum(120 + 30 * np.sin(2 * np.pi * 0.7 * t)) / RATE
    for h in range(1, 120):
        voice += np.sin(h * phase) / h
    voice = 0.15 * voice * np.clip(np.sin(2 * np.pi * 2.3 * t), 0.05, None) + 0.003 * white
    music = sum(0.08 * np.sin(2 * np.pi * f * t + i) for i, f in enumerate((220.0, 440.0, 660.0, 997.0, 3150.0)))
    hats = np.zeros(n)
    for start in range(6000, n - 3000, 12000):
        hats[start:start + 3000] = 0.3 * rng.standard_normal(3000) * np.exp(-np.arange(3000) / 600.0)
    music = music + np.diff(hats, prepend=0.0) + 0.5 * pink
    tones = sum(0.15 * np.sin(2 * np.pi * f * t + i) for i, f in enumerate((210.0, 997.0, 2510.0, 4320.0)))
    return {
        "tones": np.stack([tones, tones[::-1]], 1),
        "pink": np.stack([pink, 0.6 * pink + 0.4 * np.roll(pink, 7919)], 1),
        "voice": np.stack([voice, voice], 1),
        "music": np.stack([music, np.roll(music, 31)], 1),
    }


def measure(original, decoded, delay, crossover, top):
    """Segmental SNR below the crossover, and above it the mean and the spread of the energy error in dB."""
    length = min(len(original), len(decoded) - delay)
    a, b = original[RATE:length], decoded[delay + RATE:delay + length]
    low_a, low_b = band_pass(a, 0, crossover - 400), band_pass(b, 0, crossover - 400)
    segments = []
    for start in range(0, len(a) - 1920, 1920):
        x, e = low_a[start:start + 1920], low_a[start:start + 1920] - low_b[start:start + 1920]
        if np.mean(x * x) > 1e-6:
            segments.append(np.clip(10 * np.log10(np.sum(x * x) / max(np.sum(e * e), 1e-12)), -10, 80))
    window = np.hanning(1920)[:, None]
    errors = []
    # Over the whole file, each band of 750 Hz up to the top: a band the decoder leaves empty shows here.
    total_a = (np.abs(np.fft.rfft(a, axis=0)) ** 2).sum(1)
    total_b = (np.abs(np.fft.rfft(b, axis=0)) ** 2).sum(1)
    hz = np.fft.rfftfreq(len(a), 1 / RATE)
    worst = 0.0
    for low in np.arange(crossover, top - 700, 750.0):
        band = (hz >= low) & (hz < low + 750)
        x = total_a[band].sum()
        if x > 1e-6 * total_a.sum():
            worst = max(worst, abs(10 * np.log10(max(total_b[band].sum(), 1e-9) / x)))
    for start in range(0, len(a) - 1920, 960):
        pa = np.abs(np.fft.rfft(a[start:start + 1920] * window, axis=0)) ** 2
        pb = np.abs(np.fft.rfft(b[start:start + 1920] * window, axis=0)) ** 2
        for low in np.arange(crossover, top - 700, 750.0):
            i, j = int(low / 25), int((low + 750) / 25)
            x, y = pa[i:j].sum(), pb[i:j].sum()
            if x > 1e-3:  # about -75 dB of full scale: quieter bands are not heard under the rest
                errors.append(10 * np.log10(max(y, 1e-9) / x))
    errors = np.array(errors)
    if not errors.size:  # nothing audible up there
        errors = np.zeros(1)
    return float(np.mean(segments)), float(np.median(errors)), float(np.mean(np.abs(errors))), float(worst)


def burst(encoder, folder, bitrate, crossover):
    """A short burst of noise in silence: the delay of the low band and that of the high band."""
    rng = np.random.default_rng(3)
    x = np.zeros(RATE * 2)
    at = 40000
    x[at:at + 480] = 0.4 * rng.standard_normal(480)
    y, _ = code(encoder, np.stack([x, x], 1), bitrate, folder)
    out = []
    for low, high in ((200, crossover - 500), (crossover + 500, 15000)):
        out.append(delay_of(envelope(band_pass(x, low, high)), envelope(band_pass(y[:, 0], low, high))))
    return out


# bit rate, channels, crossover, top of the SBR range (Hz)
SETTINGS = ((32, 2, 6375, 15375), (48, 2, 6750, 16875), (64, 2, 7500, 15375), (80, 2, 8250, 18375), (32, 1, 7500, 15375))
# Lowest segmental SNR of the low band: noise like signals are coded with much noise on purpose, steady tones are not, and
# wrong band tables of the 24 kHz core would show there first.
FLOORS = {"tones": 20.0, "pink": 1.5, "voice": 6.0, "music": 4.0}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("encoder")
    parser.add_argument("--report")
    args = parser.parse_args()
    rows = ["| signal | kbit/s | ch | low band segmental SNR dB | high band error dB, median | mean absolute | worst band | x real time |",
            "|---|---|---|---|---|---|---|---|"]
    failures = []
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        low_delay, high_delay = burst(args.encoder, folder, 64, 7500)
        print("burst delay: low band %d samples, high band %d samples" % (low_delay, high_delay))
        if abs(high_delay - low_delay) > 240:
            failures.append("the high band is %d samples off the low band" % (high_delay - low_delay))
        for signal, stereo in signals().items():
            for bitrate, channels, crossover, top in SETTINGS:
                audio = stereo[:, :channels]
                decoded, speed = code(args.encoder, audio, bitrate, folder)
                snr, median, spread, worst = measure(audio, decoded, low_delay, crossover, top)
                rows.append("| %s | %d | %d | %.1f | %+.1f | %.1f | %.1f | %.0f |"
                            % (signal, bitrate, channels, snr, median, spread, worst, speed))
                if snr < FLOORS[signal]:
                    failures.append("%s %d: the low band is damaged (%.1f dB)" % (signal, bitrate, snr))
                if abs(median) > 3.0 or spread > 6.0:
                    failures.append("%s %d: the high band level is off (%+.1f, %.1f dB)" % (signal, bitrate, median, spread))
                if signal == "pink" and worst > 3.0:
                    failures.append("%s %d: a band of the high band is off by %.1f dB" % (signal, bitrate, worst))
    text = "\n".join(rows) + "\n"
    print(text)
    if args.report:
        pathlib.Path(args.report).write_text(text, encoding="utf-8")
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
