#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/chain_check.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""The whole DAB+ path against a receiver that is not ours.

synwave-encoderd codes two tones into DAB+ super frames with a dynamic label, synwave-muxd (SYNWAVE-MUX) puts them into an
ETI(NI) file and the dablin receiver decodes that file. The tones must come back, one on each side, and the receiver must not
report a damaged header, Reed-Solomon row or access unit. Usage:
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


def main():
    encoderd, muxd = (str(pathlib.Path(p).resolve()) for p in sys.argv[1:3])
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        t = np.arange(RATE * SECONDS) / RATE
        audio = np.stack([0.4 * np.sin(2 * np.pi * 1000 * t), 0.3 * np.sin(2 * np.pi * 440 * t)], 1)
        (folder / "tones.raw").write_bytes(np.round(audio * 32767).astype("<i2").tobytes())
        frames = SECONDS * 1000 // 24
        (folder / "encoderd.conf").write_text(
            "source = aac\nbitrate_kbps = 128\nsubchannel_id = 1\ndab_input = file:tones.raw\n"
            "superframe_file = programme.dabp\npace = fast\nmax_frames = %d\n" % frames, encoding="utf-8")
        (folder / "multiplex.conf").write_text(
            "[ensemble]\nid = 4FFF\nlabel = SYNWAVE Lab\nshort_label = SYNWAVE\nalarm = off\n\n"
            "[subchannel 1]\nbitrate_kbps = 128\nlevel = 3\n\n"
            "[service 4001]\nlabel = Test Tones\nshort_label = Tones\ncomponent = 1 dab+\n", encoding="utf-8")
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
        print("FAIL the receiver decoded too little")
        return 1
    middle = pcm[RATE:-RATE // 2]
    left, right = amplitude(middle[:, 0], 1000), amplitude(middle[:, 1], 440)
    leak = max(amplitude(middle[:, 0], 440), amplitude(middle[:, 1], 1000))
    print("1000 Hz left %.3f (sent 0.400), 440 Hz right %.3f (sent 0.300), crosstalk %.5f" % (left, right, leak))
    failures = []
    if abs(left - 0.4) > 0.02 or abs(right - 0.3) > 0.02 or leak > 0.005:
        failures.append("the tones did not come back")
    damage = re.findall(r"(?i)[^\n]*(?:mismatch|uncorrect|corrected|crc|firecode|sync lost)[^\n]*", log)
    if damage:
        failures.append("the receiver reports: " + " / ".join(damage[:5]))
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
