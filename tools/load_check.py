#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/load_check.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Gaps in the audio when the program that sends it comes late, on a busy computer.

A program of this script writes raw PCM at the real pace, but holds back 150 ms once a second and then catches up, while
every processor runs a busy loop. synwave-encoderd takes it as its command: input for 12 s. The figure is the number of
starved ticks and of underruns after the first three seconds. With --before an earlier build is run the same way.

    python3 tools/load_check.py build/synwave-encoderd [--before build-before/synwave-encoderd] [--report FILE]
"""

import argparse
import json
import multiprocessing
import os
import pathlib
import subprocess
import sys
import tempfile
import time

PRODUCER = """import sys, time
chunk = bytes(range(256)) * 15  # 20 ms of 16-bit stereo
start = time.monotonic()
for n in range(2000):
    due = start + n * 0.02
    if n % 50 == 25:
        time.sleep(0.15)
    wait = due - time.monotonic()
    if wait > 0:
        time.sleep(wait)
    sys.stdout.buffer.write(chunk)
    sys.stdout.buffer.flush()
"""


def busy():
    while True:
        pass


def run(service, extra):
    """(starved ticks, underruns) after the first three seconds, and starved ticks of the whole run."""
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        (folder / "producer.py").write_text(PRODUCER, encoding="utf-8")
        (folder / "encoderd.conf").write_text(
            "source = aac\nbitrate_kbps = 128\ndab_input = command:exec %s producer.py\nsuperframe_file = out.dabp\n"
            "status_file = status.json\nstatus_interval_ms = 100\nmax_frames = 500\n%s" % (sys.executable, extra),
            encoding="utf-8")
        process = subprocess.Popen([service, "--config", str(folder / "encoderd.conf")])
        early = None
        began = time.monotonic()
        while process.poll() is None:
            if early is None and time.monotonic() - began >= 3.0 and (folder / "status.json").exists():
                early = json.loads((folder / "status.json").read_text(encoding="utf-8"))["dab"]["input"]
            time.sleep(0.05)
        if process.returncode or early is None:
            raise RuntimeError("the service ended with %s" % process.returncode)
        last = json.loads((folder / "status.json").read_text(encoding="utf-8"))["dab"]["input"]
    return (last["starved_frames"] - early["starved_frames"], last.get("underruns", 0) - early.get("underruns", 0),
            last["starved_frames"])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("service")
    parser.add_argument("--before")
    parser.add_argument("--report", type=pathlib.Path)
    args = parser.parse_args()
    hogs = [multiprocessing.Process(target=busy, daemon=True) for _ in range(2 * (os.cpu_count() or 2))]
    for hog in hogs:
        hog.start()
    try:
        rows = ["| service | starved ticks, all 12 s (of 500) | of them after 3 s | underruns after 3 s |", "|---|---|---|---|"]
        before = None
        if args.before:
            before = run(str(pathlib.Path(args.before).resolve()), "")
            rows.append("| before | %d | %d | - |" % (before[2], before[0]))
        service = str(pathlib.Path(args.service).resolve())
        without = run(service, "dab_input_prefill = off\n")
        now = run(service, "")
        rows.append("| now, prefill off | %d | %d | - |" % (without[2], without[0]))
        rows.append("| now | %d | %d | %d |" % (now[2], now[0], now[1]))
    finally:
        for hog in hogs:
            hog.kill()
    text = "A program that comes 150 ms late once a second, every processor busy\n\n" + "\n".join(rows) + "\n"
    print(text)
    if args.report:
        args.report.write_text(text, encoding="utf-8")
    if now[0] > 12 or now[0] > without[0]:
        print("FAIL the prefill does not keep the gaps out: %d starved ticks" % now[0])
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
