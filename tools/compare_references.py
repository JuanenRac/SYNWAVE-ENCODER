#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/compare_references.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Measures the encoders of SYNWAVE beside reference encoders, and checks parametric stereo and Layer II.

Generated signals are coded by synwave-aacenc (AAC LC, HE-AAC, HE-AAC v2) and synwave-mp2enc, and by FFmpeg (AAC LC, MP2)
and fdkaac (the Fraunhofer FDK library: AAC LC, and HE-AAC and HE-AAC v2 with a build of the library that has them; the
one of Ubuntu does not) when they are installed. All are decoded and measured the
same way: the log spectral distance (dB, lower is closer) in bands and windows of each side, the error of the level of left
against right, and, for waveform coders, the segmental signal to noise ratio. These are objective figures, not a listening
test, and the references code with 1024 sample frames where DAB+ uses 960. The reference encoders are test programs only:
nothing of them is linked into or shipped with SYNWAVE. Only the figures of SYNWAVE are held to limits.

    python3 tools/compare_references.py build/synwave-aacenc build/synwave-mp2enc [--report FILE]
"""

import argparse
import pathlib
import shutil
import subprocess
import sys
import tempfile
import wave

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import derive_aac_tables as aac  # noqa: E402 - the binding of the decoder and the bit helpers
import sbr_check  # noqa: E402 - the signals and the access units

RATE = 48000


def decode_dab_plus(data, bitrate, core_channels, out_channels, sbr):
    """The PCM of DAB+ super frames through libfaad2 (960 sample frames, SBR and parametric stereo)."""
    import ctypes

    s = bitrate // 8
    units = []
    if sbr:
        units = sbr_check.access_units(data, bitrate)
    else:
        for at in range(0, len(data) - 120 * s + 1, 120 * s):
            frame = data[at:at + 120 * s]
            bits = "".join(format(b, "08b") for b in frame[:11])
            starts = [11] + [int(bits[24 + 12 * i:36 + 12 * i], 2) for i in range(5)] + [110 * s]
            units += [frame[starts[i]:starts[i + 1] - 2] for i in range(6)]
    f = aac.field
    if sbr:
        asc = sbr_check.configuration(core_channels)
    else:
        asc = aac.pack(f(2, 5) + f(3, 4) + f(core_channels, 4) + "100")
    faad = aac.faad
    handle = faad.NeAACDecOpen()
    try:
        config = faad.NeAACDecGetCurrentConfiguration(handle)
        config.contents.outputFormat = aac.FAAD_FMT_FLOAT
        faad.NeAACDecSetConfiguration(handle, config)
        rate, count = ctypes.c_ulong(), ctypes.c_ubyte()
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
                pcm.append(np.array(raw, dtype=np.float64).reshape(-1, info.channels)[:, :out_channels])
        return np.concatenate(pcm)
    finally:
        faad.NeAACDecClose(handle)


def ffmpeg_decode(path):
    run = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-f", "f32le", "-ac", "2", "-ar", str(RATE), "-"],
                         capture_output=True, check=True)
    if run.stderr.strip():
        raise RuntimeError("FFmpeg complains about %s: %s" % (path.name, run.stderr.decode(errors="replace")[:500]))
    return np.frombuffer(run.stdout, "<f4").reshape(-1, 2).astype(np.float64)


def write_wav(path, audio):
    with wave.open(str(path), "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(np.clip(np.round(audio * 32767), -32768, 32767).astype("<i2").tobytes())


def align(original, decoded):
    """The decoded audio shifted back by its delay, cut to the length both have."""
    a = original[:RATE * 3].sum(1)
    b = decoded[:RATE * 3].sum(1)
    delay = sbr_check.delay_of(a, b, 12000)
    length = min(len(original), len(decoded) - delay)
    return original[RATE // 2:length], decoded[delay + RATE // 2:delay + length]


def measures(original, decoded):
    a, b = align(original, decoded)
    window = np.hanning(2048)
    edges = [2, 4, 6, 9, 13, 18, 26, 38, 55, 80, 115, 165, 240, 340, 480, 680]  # bins of 23.4 Hz up to 16 kHz
    distance, balance, snr = [], [], []
    for start in range(0, len(a) - 2048, 1024):
        power = []
        for x in (a, b):
            spectrum = np.abs(np.fft.rfft(x[start:start + 2048] * window[:, None], axis=0)) ** 2
            power.append(np.array([spectrum[i:j].sum(0) for i, j in zip(edges, edges[1:])]))
        original_power, decoded_power = power
        heard = original_power > max(1e-3, 1e-5 * original_power.max())
        if heard.any():
            d = 10 * np.log10((decoded_power + 1e-3) / (original_power + 1e-3))
            distance.append(np.sqrt(np.mean(d[heard] ** 2)))
        both = heard.all(1)
        if both.any():
            ild = lambda p: np.clip(10 * np.log10((p[:, 0] + 1e-3) / (p[:, 1] + 1e-3)), -25, 25)  # noqa: E731
            balance.append(np.mean(np.abs(ild(original_power)[both] - ild(decoded_power)[both])))
        x, e = a[start:start + 1024], a[start:start + 1024] - b[start:start + 1024]
        if np.mean(x * x) > 1e-6:
            snr.append(np.clip(10 * np.log10(np.sum(x * x) / max(np.sum(e * e), 1e-12)), -10, 80))
    return (float(np.mean(distance)), float(np.mean(balance)) if balance else 0.0, float(np.mean(snr)))


def signals():
    """The signals of the SBR check, and two that have a stereo image."""
    out = sbr_check.signals(6.0)
    n = len(out["tones"])
    t = np.arange(n) / RATE
    rng = np.random.default_rng(5)
    first, second = out["voice"][:, 0], out["music"][:, 0]
    pan = 0.5 + 0.4 * np.sin(2 * np.pi * 0.3 * t)
    out["panned"] = np.stack([second * np.sqrt(pan), second * np.sqrt(1 - pan)], 1)
    out["two sides"] = np.stack([first + 0.002 * rng.standard_normal(n), 0.6 * np.roll(out["pink"][:, 0], 4800)], 1)
    return out


# mode, bit rate, how: ours is (tool, arguments), a reference is its program
CASES = (
    ("AAC LC", 128), ("HE-AAC", 64), ("HE-AAC", 48), ("HE-AAC v2", 48), ("HE-AAC v2", 32), ("MP2", 192), ("MP2", 128),
)


def ours(tools, mode, bitrate, audio, folder):
    np.clip(np.round(audio * 32767), -32768, 32767).astype("<i2").tofile(folder / "in.raw")
    if mode == "MP2":
        subprocess.run([tools[1], "--bitrate", str(bitrate), "--in", str(folder / "in.raw"), "--out", str(folder / "out.mp2")],
                       capture_output=True, check=True)
        return ffmpeg_decode(folder / "out.mp2")
    options = [] if mode == "AAC LC" else ["--sbr", "on"] + (["--ps", "on"] if mode == "HE-AAC v2" else [])
    subprocess.run([tools[0], "--bitrate", str(bitrate), "--in", str(folder / "in.raw"), "--out", str(folder / "out.dabp")]
                   + options, capture_output=True, check=True)
    return decode_dab_plus((folder / "out.dabp").read_bytes(), bitrate, 1 if mode == "HE-AAC v2" else 2, 2, mode != "AAC LC")


def reference(name, mode, bitrate, audio, folder):
    """The same signal through a reference encoder, or None when it cannot do this mode."""
    write_wav(folder / "in.wav", audio)
    if name == "FFmpeg":
        if mode not in ("AAC LC", "MP2"):
            return None
        codec = ["-c:a", "aac"] if mode == "AAC LC" else ["-c:a", "mp2"]
        target = folder / ("ref.m4a" if mode == "AAC LC" else "ref.mp2")
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(folder / "in.wav")] + codec +
                       ["-b:a", "%dk" % bitrate, str(target)], check=True)
    else:
        if mode == "MP2" or shutil.which("fdkaac") is None:
            return None
        profile = {"AAC LC": "2", "HE-AAC": "5", "HE-AAC v2": "29"}[mode]
        target = folder / "ref.m4a"
        run = subprocess.run(["fdkaac", "-S", "-p", profile, "-b", str(bitrate * 1000), "-o", str(target),
                              str(folder / "in.wav")], capture_output=True)
        if run.returncode and b"unsupported profile" in run.stderr:
            return None  # the reduced FDK library of some distributions codes AAC LC only
        run.check_returncode()
    return ffmpeg_decode(target)


# Limits of SYNWAVE's figures: the largest log spectral distance (dB) and error of left against right (dB) over the signals.
# They are set well above what is measured: they catch a broken stream, not a worse tuning. For HE-AAC v2 the distance limit is
# on the mean over the signals: with two unlike programmes on the two sides, parametric stereo (the reference too) cannot
# give each side its own spectrum back.
LIMITS = {("AAC LC", 128): (6.0, 2.0), ("HE-AAC", 64): (8.0, 3.0), ("HE-AAC", 48): (9.0, 3.5), ("HE-AAC v2", 48): (8.5, 6.0),
          ("HE-AAC v2", 32): (9.0, 6.0), ("MP2", 192): (7.0, 2.0), ("MP2", 128): (9.0, 3.0)}


def stereo_image(tools, folder):
    """What parametric stereo must keep: one side alone stays on its side, and unlike sides do not come back alike."""
    rng = np.random.default_rng(9)
    n = RATE * 4
    failures = []
    a, b = 0.1 * rng.standard_normal(n), 0.1 * rng.standard_normal(n)
    for label, audio in (("left only", np.stack([a, np.zeros(n)], 1)), ("same", np.stack([a, a], 1)),
                         ("unlike", np.stack([a, b], 1))):
        out = ours(tools, "HE-AAC v2", 48, audio, folder)[RATE:-RATE // 2]
        power = np.mean(out ** 2, axis=0)
        level = 10 * np.log10((power[0] + 1e-12) / (power[1] + 1e-12))
        alike = float(np.mean(out[:, 0] * out[:, 1]) / np.sqrt(power[0] * power[1] + 1e-24))
        print("parametric stereo, %s: left over right %.1f dB, correlation %.2f" % (label, level, alike))
        if label == "left only" and level < 18:
            failures.append("one side alone leaks into the other (%.1f dB)" % level)
        if label == "same" and (abs(level) > 1.0 or alike < 0.97):
            failures.append("two sides that are the same come back apart (%.1f dB, %.2f)" % (level, alike))
        if label == "unlike" and (abs(level) > 2.0 or alike > 0.5):
            failures.append("two unlike sides come back alike (%.1f dB, %.2f)" % (level, alike))
    return failures


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("aacenc")
    parser.add_argument("mp2enc")
    parser.add_argument("--report")
    args = parser.parse_args()
    tools = (str(pathlib.Path(args.aacenc).resolve()), str(pathlib.Path(args.mp2enc).resolve()))
    rows = ["| mode | kbit/s | encoder | spectral distance dB, mean over signals | worst signal | left/right error dB | segmental SNR dB |",
            "|---|---|---|---|---|---|---|"]
    failures = []
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        material = signals()
        for mode, bitrate in CASES:
            for encoder in ("SYNWAVE", "FFmpeg", "FDK"):
                got = []
                for signal in material.values():
                    if encoder == "SYNWAVE":
                        decoded = ours(tools, mode, bitrate, signal, folder)
                    else:
                        decoded = reference(encoder, mode, bitrate, signal, folder)
                    if decoded is None:
                        break
                    got.append(measures(signal, decoded))
                if not got:
                    continue
                distance, balance, snr = np.mean(got, axis=0)
                worst = max(g[0] for g in got)
                waveform = mode in ("AAC LC", "MP2")
                rows.append("| %s | %d | %s | %.2f | %.2f | %.2f | %s |"
                            % (mode, bitrate, encoder, distance, worst, balance, "%.1f" % snr if waveform else "-"))
                if encoder == "SYNWAVE":
                    most, apart = LIMITS[(mode, bitrate)]
                    held = distance if mode == "HE-AAC v2" else worst
                    if held > most or max(g[1] for g in got) > apart:
                        failures.append("%s %d: distance %.2f dB (limit %.1f), left/right %.2f dB (limit %.1f)"
                                        % (mode, bitrate, held, most, max(g[1] for g in got), apart))
        failures += stereo_image(tools, folder)
    text = "\n".join(rows) + "\n"
    missing = sorted({mode for mode, bitrate in CASES if mode.startswith("HE-AAC")
                      and not any(row.startswith("| %s | %d | FDK" % (mode, bitrate)) for row in rows)})
    if missing:
        text += "\nNo reference encoder here for %s (the installed FDK library, if any, codes AAC LC only).\n" % ", ".join(missing)
    print(text)
    if args.report:
        pathlib.Path(args.report).write_text(text, encoding="utf-8")
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
