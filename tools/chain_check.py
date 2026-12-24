#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/chain_check.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""The whole DAB+ path against a receiver that is not ours.

synwave-encoderd codes two tones into DAB+ super frames (or DAB Layer II frames) with a dynamic label, synwave-muxd (SYNWAVE-MUX) puts them into an
ETI(NI) file and the dablin receiver decodes that file. The tones must come back, one on each side, and the receiver must not
report a damaged header, Reed-Solomon row, access unit or CRC. It is done four times: AAC LC at 128 kbit/s; HE-AAC (SBR)
at 64 and HE-AAC v2 (parametric stereo) at 48 kbit/s, where noise from 2 to 12 kHz is added and its part above the
crossover must come back at its level; and classic DAB (Layer II) at 160 kbit/s. Usage:
python3 tools/chain_check.py build/synwave-encoderd path/to/synwave-muxd
"""

import pathlib
import re
import subprocess
import sys
import tempfile

import numpy as np

RATE = 48000
SECONDS = 12


def amplitude(x, hz):
    t = np.arange(len(x)) / RATE
    return 2 * abs(np.dot(x, np.exp(-2j * np.pi * hz * t))) / len(x)


def high_band(x):
    """The level of 9 to 12 kHz, above the crossover of the HE-AAC run."""
    spectrum = np.fft.rfft(x)
    f = np.fft.rfftfreq(len(x), 1 / RATE)
    return float(np.sqrt(2 * np.sum(np.abs(spectrum[(f >= 9000) & (f < 12000)]) ** 2)) / len(x))


def run_chain(encoderd, muxd, codec, bitrate):
    sbr = codec in ("HE-AAC", "HE-AAC v2")
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        t = np.arange(RATE * SECONDS) / RATE
        audio = np.stack([0.4 * np.sin(2 * np.pi * 1000 * t), 0.3 * np.sin(2 * np.pi * 440 * t)], 1)
        sent_high = 0.0
        if sbr:
            spectrum = np.fft.rfft(np.random.default_rng(1).standard_normal(len(t)))
            f = np.fft.rfftfreq(len(t), 1 / RATE)
            spectrum[(f < 2000) | (f >= 12000)] = 0  # also below the crossover: the copy that SBR works from
            noise = np.fft.irfft(spectrum, len(t))
            noise *= 0.09 / np.std(noise)
            audio += noise[:, None]
            sent_high = high_band(noise)
        (folder / "tones.raw").write_bytes(np.round(audio * 32767).astype("<i2").tobytes())
        frames = SECONDS * 1000 // 24
        (folder / "encoderd.conf").write_text(
            "source = %s\nbitrate_kbps = %d\nsubchannel_id = 1\ndab_input = file:tones.raw\n"
            "superframe_file = programme.dabp\npace = fast\nmax_frames = %d\n%s"
            % ("mp2" if codec == "MP2" else "aac", bitrate, frames,
               "sbr = on\nps = %s\n" % ("on" if codec == "HE-AAC v2" else "off") if sbr else ""),
            encoding="utf-8")
        (folder / "multiplex.conf").write_text(
            "[ensemble]\nid = 4FFF\nlabel = SYNWAVE Lab\nshort_label = SYNWAVE\nalarm = off\n\n"
            "[subchannel 1]\nbitrate_kbps = %d\nlevel = 3\n%s\n"
            "[service 4001]\nlabel = Test Tones\nshort_label = Tones\ncomponent = 1 %s\n" % (bitrate, "protection = uep\n" if codec == "MP2" else "", "dab" if codec == "MP2" else "dab+"),
            encoding="utf-8")
        (folder / "muxd.conf").write_text(
            "multiplex_file = multiplex.conf\ninput.1 = file:programme.dabp\neti_file = out.eti\npace = fast\n"
            "max_frames = %d\n" % (frames - 10), encoding="utf-8")
        subprocess.run([encoderd, "--config", str(folder / "encoderd.conf")], check=True, timeout=120)
        subprocess.run([muxd, "--config", str(folder / "muxd.conf")], check=True, timeout=120)
        size = (folder / "out.eti").stat().st_size
        print("super frames %d bytes, ETI %d frames" % ((folder / "programme.dabp").stat().st_size, size // 6144))
        run = subprocess.run(["dablin", "-f", "eti", "-s", "0x4001", "-p", str(folder / "out.eti")],
                             capture_output=True, timeout=180)
    log = run.stderr.decode(errors="replace")
    print(log[-4000:])
    # dablin writes the PCM of its decoder: 32 bit floats, two channels
    pcm = np.frombuffer(run.stdout[: len(run.stdout) // 8 * 8], "<f4").reshape(-1, 2).astype(np.float64)
    seconds = len(pcm) / RATE
    print("decoded %.2f s" % seconds)
    if seconds < SECONDS - 3:
        return ["the receiver decoded too little"]
    middle = pcm[RATE:-RATE // 2]
    left, right = amplitude(middle[:, 0], 1000), amplitude(middle[:, 1], 440)
    leak = max(amplitude(middle[:, 0], 440), amplitude(middle[:, 1], 1000))
    print("1000 Hz left %.3f (sent 0.400), 440 Hz right %.3f (sent 0.300), crosstalk %.5f" % (left, right, leak))
    failures = []
    if sbr:
        got = [high_band(middle[:, c]) for c in range(2)]
        print("9 to 12 kHz: sent %.4f, left %.4f, right %.4f" % (sent_high, got[0], got[1]))
        if any(abs(20 * np.log10(max(g, 1e-9) / sent_high)) > 4.0 for g in got):
            failures.append("the band above the crossover did not come back")
        if "HE-AAC" not in log:
            failures.append("the receiver did not see HE-AAC")
    if codec == "HE-AAC v2":
        # Parametric stereo says only how loud each side is in a band: the tones come back on their sides, not alone.
        if "Parametric Stereo" not in log and "HE-AAC v2" not in log:
            failures.append("the receiver did not see parametric stereo")
        if left < 0.25 or right < 0.18 or leak > 0.3 * min(left, right):
            failures.append("the tones did not come back on their sides")
    elif abs(left - 0.4) > 0.02 or abs(right - 0.3) > 0.02 or leak > 0.005:
        failures.append("the tones did not come back")
    damage = re.findall(r"(?i)[^\n]*(?:mismatch|uncorrect|corrected|crc|firecode|sync lost)[^\n]*", log)
    if damage:
        failures.append("the receiver reports: " + " / ".join(damage[:5]))
    return failures


def main():
    encoderd, muxd = (str(pathlib.Path(p).resolve()) for p in sys.argv[1:3])
    failures = []
    for codec, bitrate in (("AAC LC", 128), ("HE-AAC", 64), ("HE-AAC v2", 48), ("MP2", 160)):
        name = "%s at %d kbit/s" % (codec, bitrate)
        print("==", name, flush=True)
        failures += ["%s: %s" % (name, f) for f in run_chain(encoderd, muxd, codec, bitrate)]
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
