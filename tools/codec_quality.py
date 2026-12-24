#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/codec_quality.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Checks the AAC encoder against a decoder that is not ours, and measures the quality.

Test signals are generated, coded by synwave-aacenc, decoded by FFmpeg (its own AAC decoder) and compared with the input:
signal to noise ratio over the whole file, segmental SNR, and a perceptually weighted noise-to-mask figure. These are
objective figures, not a listening test. Usage: python3 tools/codec_quality.py build/synwave-aacenc [--report FILE]
"""

import argparse
import pathlib
import subprocess
import sys
import tempfile

import numpy as np

RATE = 48000
DELAY = 1920  # samples by which the decoded output is late


def signals(seconds=6.0):
    n = int(RATE * seconds)
    t = np.arange(n) / RATE
    rng = np.random.default_rng(1)
    tones = sum(0.15 * np.sin(2 * np.pi * f * t + i) for i, f in enumerate((220.0, 997.0, 3150.0, 7040.0)))
    sweep = 0.4 * np.sin(2 * np.pi * (50.0 * t + (12000.0 - 50.0) / (2 * seconds) * t * t))
    white = rng.standard_normal(n)
    spectrum = np.fft.rfft(white)
    spectrum /= np.sqrt(np.maximum(np.fft.rfftfreq(n, 1 / RATE), 20.0))  # pink
    pink = np.fft.irfft(spectrum, n)
    pink *= 0.12 / np.std(pink)
    clicks = np.zeros(n)
    for start in range(4000, n - 2000, 11000):
        clicks[start:start + 1500] = 0.6 * rng.standard_normal(1500) * np.exp(-np.arange(1500) / 200.0)
    voice = np.zeros(n)  # harmonics with a moving pitch and syllables
    phase = 2 * np.pi * np.cumsum(120 + 30 * np.sin(2 * np.pi * 0.7 * t)) / RATE
    for h in range(1, 40):
        voice += np.sin(h * phase) / h ** 1.2
    voice *= 0.2 * np.clip(np.sin(2 * np.pi * 2.3 * t), 0, None)
    return {
        "tones": np.stack([tones, tones[::-1]], 1),
        "sweep": np.stack([sweep, 0.5 * sweep], 1),
        "pink": np.stack([pink, 0.6 * pink + 0.4 * np.roll(pink, 7919)], 1),
        "clicks": np.stack([clicks, clicks], 1),
        "voice": np.stack([voice, voice], 1),
    }


def low_pass(x, hz=16000.0):
    """Both sides are compared below 16 kHz: above that the encoder cuts the bandwidth on purpose at lower bit rates."""
    spectrum = np.fft.rfft(x, axis=0)
    spectrum[np.fft.rfftfreq(len(x), 1 / RATE) > hz] = 0
    return np.fft.irfft(spectrum, len(x), axis=0)


def reference(folder, audio, bitrate):
    """The same audio through FFmpeg's own AAC LC encoder (1024 sample frames, not usable for DAB+), for comparison."""
    (folder / "ref.raw").write_bytes(pcm16(audio).tobytes())
    channels = str(audio.shape[1])
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", str(RATE), "-ac", channels, "-i",
                    str(folder / "ref.raw"), "-c:a", "aac", "-b:a", "%dk" % bitrate, str(folder / "ref.m4a")], check=True)
    run = subprocess.run(["ffmpeg", "-v", "error", "-i", str(folder / "ref.m4a"), "-f", "f32le", "-"],
                         capture_output=True, check=True)
    return np.frombuffer(run.stdout, "<f4").reshape(-1, audio.shape[1]).astype(np.float64)


def measure(original, decoded):
    length = min(len(original), len(decoded))
    a = low_pass(original[RATE // 2:length])
    b = low_pass(decoded[RATE // 2:length])
    noise = a - b
    snr = 10 * np.log10(np.sum(a * a) / max(np.sum(noise * noise), 1e-12))
    segments, ratios = [], []
    window = np.hanning(2048)
    edges = np.unique(np.round(np.geomspace(3, 800, 30)).astype(int))  # about 70 Hz to 19 kHz
    for start in range(0, len(a) - 2048, 1024):
        for c in range(a.shape[1]):
            x = a[start:start + 2048, c]
            e = noise[start:start + 2048, c]
            if np.mean(x * x) < 1e-6:
                continue
            segments.append(np.clip(10 * np.log10(np.sum(x * x) / max(np.sum(e * e), 1e-12)), -10, 80))
            px = np.abs(np.fft.rfft(x * window)) ** 2
            pe = np.abs(np.fft.rfft(e * window)) ** 2
            floor = 1e-4  # about the threshold in quiet for these units
            for low, high in zip(edges[:-1], edges[1:]):
                ratios.append(pe[low:high].sum() / (px[low:high].sum() * 0.1 + floor * (high - low)))
    ratios = np.array(ratios)
    return snr, float(np.mean(segments)), 10 * np.log10(np.mean(ratios) + 1e-12)


def pcm16(x):
    return np.clip(np.round(x * 32767), -32768, 32767).astype("<i2")


def decode(path, channels):
    run = subprocess.run(["ffmpeg", "-v", "error", "-xerror", "-f", "loas", "-i", str(path), "-f", "f32le",
                          "-ac", str(channels), "-"], capture_output=True)
    if run.returncode or run.stderr:
        raise RuntimeError("the decoder complains: " + run.stderr.decode(errors="replace")[:600])
    return np.frombuffer(run.stdout, "<f4").reshape(-1, channels).astype(np.float64)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("encoder")
    parser.add_argument("--report")
    args = parser.parse_args()
    rows = ["| signal | kbit/s | ch | SNR dB | segmental SNR dB | weighted noise/mask dB | x real time | FFmpeg aac segmental SNR dB |", "|---|---|---|---|---|---|---|---|"]
    failures = []
    # Lowest segmental SNR accepted at 128 kbit/s stereo: a broken table or syntax gives a few dB at most.
    floors = {"tones": 30.0, "sweep": 30.0, "pink": 8.0, "clicks": 12.0, "voice": 25.0}
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        for name, stereo in signals().items():
            results = {}
            for bitrate, channels in ((64, 2), (96, 2), (128, 2), (192, 2), (64, 1)):
                audio = stereo[:, :channels]
                (folder / "in.raw").write_bytes(pcm16(audio).tobytes())
                out = subprocess.run([args.encoder, "--bitrate", str(bitrate), "--channels", str(channels), "--in",
                                      str(folder / "in.raw"), "--loas", str(folder / "out.loas")],
                                     capture_output=True, text=True, check=True).stdout
                speed = float(out.split("realtime_factor=")[1])
                decoded = decode(folder / "out.loas", channels)[DELAY:]
                snr, segmental, nmr = measure(audio, decoded)
                results[(bitrate, channels)] = segmental
                other = measure(audio, reference(folder, audio, bitrate))[1]
                rows.append("| %s | %d | %d | %.1f | %.1f | %.1f | %.0f | %.1f |"
                            % (name, bitrate, channels, snr, segmental, nmr, speed, other))
            if results[(128, 2)] < floors[name]:
                failures.append("%s: segmental SNR %.1f dB at 128 kbit/s" % (name, results[(128, 2)]))
            if results[(192, 2)] + 0.5 < results[(64, 2)]:
                failures.append("%s: more bits give less quality" % name)
    text = "\n".join(rows) + "\n"
    print(text)
    if args.report:
        pathlib.Path(args.report).write_text(text, encoding="utf-8")
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
