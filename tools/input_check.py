#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/input_check.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""The gst:, vlc: and jack: inputs with the real programs.

synwave-encoderd takes a tone from a GStreamer pipeline, from a file that VLC plays and from a JACK client (a dummy JACK
server, the tone connected to the ports of the service), codes it, and its level meter and status must show the tone. Needs
gst-launch-1.0, cvlc, jackd, jack_lsp and jack_connect; not as root (VLC). Usage:

    python3 tools/input_check.py build/synwave-encoderd
"""

import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time
import wave

import numpy as np

RATE = 48000


def service(encoderd, folder, source, during=None):
    (folder / "encoderd.conf").write_text(
        "source = aac\nbitrate_kbps = 128\ndab_input = %s\nsuperframe_file = out.dabp\nstatus_file = status.json\n"
        "status_interval_ms = 200\nmax_frames = 420\n" % source, encoding="utf-8")
    process = subprocess.Popen([encoderd, "--config", str(folder / "encoderd.conf")], env=os.environ)
    try:
        if during:
            during()
        process.wait(timeout=60)
    finally:
        if process.poll() is None:
            process.kill()
    if process.returncode:
        raise RuntimeError("synwave-encoderd ended with %s" % process.returncode)
    return json.loads((folder / "status.json").read_text(encoding="utf-8"))["dab"]


def ports():
    return subprocess.run(["jack_lsp", "-p"], capture_output=True, text=True).stdout.splitlines()


def connect_tone():
    """Every output port of the client `tone` to an input port of the client `synwavein`, when both are there."""
    for _ in range(100):
        names = [line for line in ports() if not line.startswith("\t")]
        out = sorted(n for n in names if n.startswith("tone:"))
        into = sorted(n for n in names if n.startswith("synwavein:"))
        if out and into:
            for index, port in enumerate(into):
                subprocess.run(["jack_connect", out[index % len(out)], port], check=True)
            return
        time.sleep(0.1)
    raise RuntimeError("the JACK ports did not appear: %s" % ports())


def main():
    encoderd = str(pathlib.Path(sys.argv[1]).resolve())
    failures = []

    def expect(what, dab, least_seconds_missing=2.0):
        input_status, level = dab["input"], dab["level"]
        missing = input_status["starved_frames"] * 0.024
        good = level["rms_dbfs"][0] > -30.0 and missing <= least_seconds_missing
        print("%s %s: %s %s" % ("ok  " if good else "FAIL", what, json.dumps(input_status), json.dumps(level)), flush=True)
        if not good:
            failures.append(what)

    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        expect("GStreamer", service(encoderd, folder, "gst:audiotestsrc is-live=true wave=sine freq=1000 volume=0.5"))
        tone = np.round(16000 * np.sin(2 * np.pi * 1000 * np.arange(RATE * 30) / RATE)).astype("<i2")
        with wave.open(str(folder / "tone.wav"), "wb") as out:
            out.setnchannels(2)
            out.setsampwidth(2)
            out.setframerate(RATE)
            out.writeframes(np.repeat(tone, 2).tobytes())
        expect("GStreamer file", service(encoderd, folder, "gst:filesrc location=tone.wav ! decodebin"))
        expect("VLC", service(encoderd, folder, "vlc:tone.wav"), 4.0)  # VLC takes a while to start the first time

        server = subprocess.Popen(["jackd", "--no-realtime", "-d", "dummy", "-r", str(RATE), "-p", "1024"])
        player = None
        try:
            time.sleep(1.5)
            player = subprocess.Popen(["gst-launch-1.0", "-q", "audiotestsrc", "is-live=true", "freq=1000", "volume=0.5", "!",
                                       "audio/x-raw,rate=48000,channels=2", "!", "audioconvert", "!", "jackaudiosink",
                                       "client-name=tone", "connect=none"])
            expect("JACK", service(encoderd, folder, "jack:synwavein", connect_tone), 4.0)
        finally:
            for process in (player, server):
                if process:
                    process.kill()
                    process.wait()
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
