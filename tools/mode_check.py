#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/mode_check.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Every codec, channel mode, sample rate and bit rate of the two encoders, decoded by decoders that are not ours.

Each combination is coded by the offline tool from two tones (1000 Hz left, 440 Hz right) and either refused with a reason
or decoded (libfaad2 for DAB+, FFmpeg for Layer II) and checked: channel count, sample rate and each tone on its side. Which
combinations must be refused is written here; a refusal that is not expected, or the other way round, is a failure. The table
of the result is the support matrix of docs/SUPPORT_MATRIX.md.

    python3 tools/mode_check.py build/synwave-aacenc build/synwave-mp2enc [--report FILE]
"""

import argparse
import ctypes
import pathlib
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import derive_aac_tables as aac  # noqa: E402 - the binding of the decoder and the bit helpers

SECONDS = 1.5
MP2_RATES = {48000: (32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384),
             24000: (8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160)}
AAC_MODES = ("mono", "stereo", "joint_stereo", "parametric_stereo", "dual_mono")
MP2_MODES = ("mono", "stereo", "joint_stereo", "dual_mono", "parametric_stereo")


def tones(rate, channels):
    t = np.arange(int(rate * SECONDS)) / rate
    left, right = 0.4 * np.sin(2 * np.pi * 1000 * t), 0.3 * np.sin(2 * np.pi * 440 * t)
    audio = np.stack([left, right], 1) if channels == 2 else (left + right)[:, None]
    return np.round(audio * 32767).astype("<i2")


def amplitude(x, hz, rate):
    t = np.arange(len(x)) / rate
    w = np.hanning(len(x))
    return 2 * np.abs(np.sum(x * w * np.exp(-2j * np.pi * hz * t))) / w.sum()


def super_frames(data, bitrate):
    """(flags, access units) of DAB+ super frames."""
    s = bitrate // 8
    units, flags = [], None
    for at in range(0, len(data) - 120 * s + 1, 120 * s):
        frame = data[at:at + 120 * s]
        dac48, sbr, stereo, ps = [(frame[2] >> bit) & 1 for bit in (6, 5, 4, 3)]
        flags = (dac48, sbr, stereo, ps)
        count = {(0, 1): 2, (1, 1): 3, (0, 0): 4, (1, 0): 6}[(dac48, sbr)]
        header = 3 + (12 * (count - 1) + 7) // 8
        bits = "".join(format(b, "08b") for b in frame[:header])
        starts = [header] + [int(bits[24 + 12 * i:36 + 12 * i], 2) for i in range(count - 1)] + [110 * s]
        units += [frame[starts[i]:starts[i + 1] - 2] for i in range(count)]
    return flags, units


def decode_dab_plus(data, bitrate):
    """(flags, PCM of channels columns, rate) through libfaad2."""
    flags, units = super_frames(data, bitrate)
    dac48, sbr, stereo, _ = flags
    f = aac.field
    index = 3 if dac48 else 5
    channels = 2 if stereo else 1
    if sbr:
        asc = aac.pack(f(2, 5) + f(index + 3, 4) + f(channels, 4) + "100" + f(0x2B7, 11) + f(5, 5) + "1" + f(index, 4))
    else:
        asc = aac.pack(f(2, 5) + f(index, 4) + f(channels, 4) + "100")
    faad = aac.faad
    handle = faad.NeAACDecOpen()
    try:
        config = faad.NeAACDecGetCurrentConfiguration(handle)
        config.contents.outputFormat = aac.FAAD_FMT_FLOAT
        faad.NeAACDecSetConfiguration(handle, config)
        rate, count = ctypes.c_ulong(), ctypes.c_ubyte()
        if faad.NeAACDecInit2(handle, asc, len(asc), ctypes.byref(rate), ctypes.byref(count)) < 0:
            raise RuntimeError("the decoder refuses the configuration")
        pcm, got_rate = [], 0
        for number, unit in enumerate(units):
            info = aac.Info()
            out = faad.NeAACDecDecode(handle, ctypes.byref(info), unit, len(unit))
            if info.error:
                raise RuntimeError("the decoder refuses access unit %d: error %d" % (number, info.error))
            if info.samples:
                raw = np.ctypeslib.as_array(ctypes.cast(out, ctypes.POINTER(ctypes.c_float)), (info.samples,))
                pcm.append(np.array(raw, dtype=np.float64).reshape(-1, info.channels))
                got_rate = info.samplerate
        return flags, np.concatenate(pcm), got_rate
    finally:
        faad.NeAACDecClose(handle)


def expected_refusal(codec, mode, rate, bitrate):
    """Why this combination must be refused, or None when it must work."""
    if codec == "MP2":
        if mode == "parametric_stereo":
            return "Layer II has no parametric stereo"
        single = mode == "mono"
        if rate == 48000 and not single and bitrate in (32, 48, 56, 80):
            return "single channel only"
        if rate == 48000 and single and bitrate > 192:
            return "not for a single channel"
        return None
    if mode == "dual_mono":
        return "DAB+ has no dual mono"
    sbr = codec != "AAC LC" or bitrate <= 48
    if codec == "HE-AAC v2" and mode != "parametric_stereo" or codec != "HE-AAC v2" and mode == "parametric_stereo":
        return "not this codec"
    if mode == "parametric_stereo" and bitrate < 16:
        return "too low for parametric stereo"
    core = 1 if mode in ("mono", "parametric_stereo") else 2
    # the fewest bytes an access unit may have: our own limit, 24 a channel with SBR and 16 without
    units = {(32000, True): 2, (48000, True): 3, (32000, False): 4, (48000, False): 6}[(rate, sbr)]
    subchannels = bitrate // 8
    header = 3 + (12 * (units - 1) + 7) // 8
    payload = 110 * subchannels - header - 2 * units
    return "too low" if payload < (24 * core if sbr else 16) * units else None


def one(job):
    tools, codec, mode, rate, bitrate = job
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        source_rate = 48000 if codec == "MP2" else rate
        channels = 1 if mode == "mono" else 2
        tones(source_rate, 2).tofile(folder / "in.raw")
        out = folder / "out.bin"
        if codec == "MP2":
            command = [tools[1], "--bitrate", str(bitrate), "--rate", str(rate), "--mode", mode, "--channels", "2"]
        else:
            command = [tools[0], "--bitrate", str(bitrate), "--rate", str(rate), "--mode", mode, "--channels", "2"]
            if codec != "AAC LC":
                command += ["--sbr", "on"]
        run = subprocess.run(command + ["--in", str(folder / "in.raw"), "--out", str(out)], capture_output=True, timeout=300)
        refusal = expected_refusal(codec, mode, rate, bitrate)
        if run.returncode:
            text = run.stderr.decode(errors="replace").strip()
            if not refusal or len(text) < 20:
                return job, "failed", "refused: " + text
            return job, "refused", text.split(": ", 1)[1]
        if refusal and refusal != "not this codec":
            return job, "failed", "accepted, expected a refusal (%s)" % refusal
        try:
            if codec == "MP2":
                raw = subprocess.run(["ffmpeg", "-v", "error", "-xerror", "-i", str(out), "-f", "f32le", "-"],
                                     capture_output=True, check=True)
                if raw.stderr.strip():
                    raise RuntimeError(raw.stderr.decode(errors="replace")[:200])
                head = out.read_bytes()[:4]
                wanted = {"mono": 3, "stereo": 0, "joint_stereo": 1, "dual_mono": 2}[mode]
                if (head[3] >> 6) != wanted and not (mode == "joint_stereo" and head[3] >> 6 == 0):
                    raise RuntimeError("header says mode %d" % (head[3] >> 6))
                pcm = np.frombuffer(raw.stdout, "<f4").reshape(-1, channels).astype(np.float64)
                got_rate = rate
            else:
                flags, pcm, got_rate = decode_dab_plus(out.read_bytes(), bitrate)
                sbr = codec != "AAC LC" or bitrate <= 48
                wanted = (int(rate == 48000), int(sbr), int(mode in ("stereo", "joint_stereo")), int(mode == "parametric_stereo"))
                if flags != wanted:
                    raise RuntimeError("the super frame says %s, wanted %s" % (flags, wanted))
            if got_rate != rate:
                raise RuntimeError("decoded at %d" % got_rate)
            middle = pcm[int(rate * 0.4):int(rate * 1.2)]
            if len(middle) < rate * 0.7:
                raise RuntimeError("too little audio")
            left = middle[:, 0]
            right = middle[:, -1]
            high = bitrate / (2 if channels == 2 and mode != "parametric_stereo" else 1)
            floor = 0.15 if high >= 24 else 0.05
            if mode == "mono":
                got = (amplitude(left, 1000, rate), amplitude(left, 440, rate))
                good = got[0] > floor * 0.5 and got[1] > floor * 0.4
            else:
                got = (amplitude(left, 1000, rate), amplitude(right, 440, rate))
                good = got[0] > floor and got[1] > floor * 0.7
                if mode in ("stereo", "dual_mono", "joint_stereo") and high >= 48:
                    good = good and amplitude(left, 440, rate) < 0.1 and amplitude(right, 1000, rate) < 0.1
            if not good:
                raise RuntimeError("tones not found: %s" % (got,))
        except Exception as error:  # noqa: BLE001 - every problem of a combination is reported
            return job, "failed", str(error)
    return job, "ok", ""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("aacenc")
    parser.add_argument("mp2enc")
    parser.add_argument("--report")
    args = parser.parse_args()
    tools = (str(pathlib.Path(args.aacenc).resolve()), str(pathlib.Path(args.mp2enc).resolve()))
    jobs = []
    for codec in ("AAC LC", "HE-AAC", "HE-AAC v2"):
        for mode in AAC_MODES:
            if (codec == "HE-AAC v2") != (mode == "parametric_stereo") and mode != "dual_mono":
                continue
            for rate in (32000, 48000):
                jobs += [(tools, codec, mode, rate, bitrate) for bitrate in range(8, 193, 8)]
    for mode in MP2_MODES:
        for rate, rates in MP2_RATES.items():
            jobs += [(tools, "MP2", mode, rate, bitrate) for bitrate in rates]
    with ProcessPoolExecutor(4) as pool:
        results = list(pool.map(one, jobs, chunksize=4))
    failures = [(j, why) for j, state, why in results if state == "failed"]
    rows = ["| codec | mode | sample rate | bit rates that work (kbit/s) | refused, with the reason of the tool |", "|---|---|---|---|---|"]
    keys = []
    for j, _, _ in results:
        if j[1:4] not in keys:
            keys.append(j[1:4])
    for key in keys:
        mine = [(j[4], state, why) for j, state, why in results if j[1:4] == key]
        works = [str(b) for b, state, _ in mine if state == "ok"]
        reasons = {}
        for b, state, why in mine:
            if state == "refused":
                reasons.setdefault(why, []).append(str(b))
        rows.append("| %s | %s | %d | %s | %s |" % (
            key[0], key[1], key[2], ", ".join(works) or "none",
            "; ".join("%s: %s" % ("all" if not works and len(v) == len(mine) else ", ".join(v), k) for k, v in reasons.items()) or "-"))
    text = "\n".join(rows) + "\n"
    print(text)
    print("%d combinations: %d decoded, %d refused, %d failed" % (
        len(results), sum(s == "ok" for _, s, _ in results), sum(s == "refused" for _, s, _ in results), len(failures)))
    if args.report:
        pathlib.Path(args.report).write_text(text, encoding="utf-8")
    for job, why in failures[:60]:
        print("FAIL %s %s %d %d: %s" % (job[1], job[2], job[3], job[4], why))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
