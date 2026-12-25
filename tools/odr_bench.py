#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/odr_bench.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Quality, processor time and memory of the DAB+ and DAB encoders beside ODR-AudioEnc.

The same generated signals are coded by SYNWAVE (the build given with --build, and with --before an earlier one) and by
odr-audioenc (--odr), and decoded by the same decoders (libfaad2 for DAB+, FFmpeg for Layer II). The figures are the log
spectral distance (dB, lower is closer), the error of the level of left against right and, for waveform coders, the segmental
signal to noise ratio: objective figures, not a listening test. Processor time and peak memory are those of a whole program
coding one minute: synwave-encoderd as a service (pace = fast) and odr-audioenc from a file to a file, both without PAD.
ODR-AudioEnc is a test program here: nothing of it is part of SYNWAVE.

    python3 tools/odr_bench.py --build build [--before build-before] --odr path/to/odr-audioenc [--report FILE]
"""

import argparse
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import compare_references as compare  # noqa: E402 - the signals and the measures
import mode_check  # noqa: E402 - DAB+ through libfaad2

RATE = 48000
MINUTE_FRAMES = 2500  # of 24 ms

# name, bit rate, codec, channel mode, extra options of synwave-aacenc, service keys, options of odr-audioenc
CASES = (
    ("AAC LC", 128, "aac", "stereo", [], "", ["--aaclc"]),
    ("HE-AAC", 64, "aac", "stereo", ["--sbr", "on"], "sbr = on\n", ["--sbr"]),
    ("HE-AAC", 48, "aac", "stereo", ["--sbr", "on"], "sbr = on\n", ["--sbr"]),
    ("HE-AAC v2", 48, "aac", "stereo", ["--sbr", "on", "--ps", "on"], "sbr = on\nps = on\n", ["--ps"]),
    ("HE-AAC v2", 32, "aac", "stereo", ["--sbr", "on", "--ps", "on"], "sbr = on\nps = on\n", ["--ps"]),
    ("MP2 stereo", 192, "mp2", "stereo", [], "channel_mode = stereo\n", ["--dab", "--dabmode", "s"]),
    ("MP2 stereo", 128, "mp2", "stereo", [], "channel_mode = stereo\n", ["--dab", "--dabmode", "s"]),
    ("MP2 joint", 128, "mp2", "joint_stereo", [], "channel_mode = joint_stereo\n", ["--dab", "--dabmode", "j"]),
    ("MP2 joint", 96, "mp2", "joint_stereo", [], "channel_mode = joint_stereo\n", ["--dab", "--dabmode", "j"]),
)


def raw(path, audio):
    np.clip(np.round(audio * 32767), -32768, 32767).astype("<i2").tofile(path)


def decoded(path, codec, bitrate):
    if codec == "mp2":
        return compare.ffmpeg_decode(path)
    _, pcm, rate = mode_check.decode_dab_plus(path.read_bytes(), bitrate)
    if rate != RATE:
        raise RuntimeError("%s decodes at %d Hz" % (path.name, rate))
    return pcm


def ours(build, case, options, folder):
    _, bitrate, codec, mode, extra, _, _ = case
    out = folder / ("out.mp2" if codec == "mp2" else "out.dabp")
    program = "synwave-mp2enc" if codec == "mp2" else "synwave-aacenc"
    command = [str(build / program), "--bitrate", str(bitrate), "--in", str(folder / "in.raw"), "--out", str(out)]
    command += ["--mode", mode] + (extra if codec == "aac" else []) + options
    subprocess.run(command, check=True, capture_output=True)
    return decoded(out, codec, bitrate)


def theirs(odr, case, folder):
    _, bitrate, codec, _, _, _, options = case
    out = folder / ("odr.mp2" if codec == "mp2" else "odr.dabp")
    out.unlink(missing_ok=True)
    command = [str(odr), "-i", str(folder / "in.raw"), "-f", "raw", "-r", "48000", "-c", "2", "-b", str(bitrate), "-o", str(out)]
    run = subprocess.run(command + options, capture_output=True, timeout=600)
    if not out.exists() or out.stat().st_size == 0:
        raise RuntimeError("odr-audioenc gave nothing: %s" % run.stderr.decode(errors="replace")[-800:])
    return decoded(out, codec, bitrate)


def cost(command, folder):
    """Processor seconds and peak resident memory in MB of one run."""
    times = folder / "time.txt"
    run = subprocess.run(["/usr/bin/time", "-o", str(times), "-f", "%U %S %M"] + command, capture_output=True, timeout=900)
    user, system, peak = times.read_text().split()[-3:]
    if run.returncode and not str(command[0]).endswith("odr-audioenc"):  # odr-audioenc ends a file with a status of its own
        raise RuntimeError("%s: %s" % (command[0], run.stderr.decode(errors="replace")[-800:]))
    return float(user) + float(system), int(peak) / 1024.0


def service_cost(build, case, keys, folder):
    _, bitrate, codec, _, _, service, _ = case
    (folder / "service.conf").write_text(
        "source = %s\nbitrate_kbps = %d\ndab_input = file:loop.wav\nsuperframe_file = service.out\npace = fast\n"
        "silence_after_s = 0\nmax_frames = %d\n%s%s" % (codec, bitrate, MINUTE_FRAMES, service, keys), encoding="utf-8")
    return cost([str(build / "synwave-encoderd"), "--config", str(folder / "service.conf")], folder)


def odr_cost(odr, case, folder):
    _, bitrate, codec, _, _, _, options = case
    out = folder / "odr.minute"
    out.unlink(missing_ok=True)
    return cost([str(odr), "-i", str(folder / "minute.raw"), "-f", "raw", "-r", "48000", "-c", "2", "-b", str(bitrate),
                 "-o", str(out)] + options, folder)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", required=True, type=pathlib.Path)
    parser.add_argument("--before", type=pathlib.Path)
    parser.add_argument("--odr", required=True, type=pathlib.Path)
    parser.add_argument("--report", type=pathlib.Path)
    args = parser.parse_args()
    build = args.build.resolve()
    odr = args.odr.resolve()

    quality = ["| mode | kbit/s | encoder | spectral distance dB, mean | worst signal | left/right error dB | segmental SNR dB |",
               "|---|---|---|---|---|---|---|"]
    costs = ["| mode | kbit/s | encoder | processor s per minute of audio | peak memory MB |", "|---|---|---|---|---|"]
    material = compare.signals()
    mix = np.concatenate(list(material.values()))
    failures = []
    same = []
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        minute = np.tile(mix, (RATE * 60 // len(mix) + 1, 1))[:RATE * 60]
        raw(folder / "minute.raw", minute)
        compare.write_wav(folder / "loop.wav", minute[:RATE * 10])
        for case in CASES:
            label, bitrate, codec = case[0], case[1], case[2]
            encoders = []
            if args.before:
                encoders.append(("SYNWAVE before", args.before.resolve(), [], ""))
            encoders.append(("SYNWAVE", build, [], ""))
            encoders.append(("SYNWAVE tuned", build, ["--psy-model", "tuned"], "psy_model = tuned\n"))
            if label.startswith("HE-AAC"):
                encoders.append(("SYNWAVE tuned, header once", build, ["--psy-model", "tuned", "--sbr-header-once", "on"],
                                 "psy_model = tuned\nsbr_header_once = on\n"))
            encoders.append(("ODR-AudioEnc", None, None, None))
            for encoder, tools, options, keys in encoders:
                try:
                    got = []
                    for signal in material.values():
                        raw(folder / "in.raw", signal)
                        out = theirs(odr, case, folder) if tools is None else ours(tools, case, options, folder)
                        if codec == "mp2" and args.before and encoder == "SYNWAVE":  # did the frames change?
                            now = (folder / "out.mp2").read_bytes()
                            ours(args.before.resolve(), case, options, folder)
                            same.append(now == (folder / "out.mp2").read_bytes())
                        got.append(compare.measures(signal, out))
                    distance, balance, snr = np.mean(got, axis=0)
                    quality.append("| %s | %d | %s | %.2f | %.2f | %.2f | %s |"
                                   % (label, bitrate, encoder, distance, max(g[0] for g in got), balance,
                                      "%.1f" % snr if label.startswith(("AAC LC", "MP2")) else "-"))
                    seconds, memory = odr_cost(odr, case, folder) if tools is None else service_cost(tools, case, keys, folder)
                    costs.append("| %s | %d | %s | %.2f | %.1f |" % (label, bitrate, encoder, seconds, memory))
                except (RuntimeError, subprocess.SubprocessError) as problem:
                    failures.append("%s %d %s: %s" % (label, bitrate, encoder, problem))
    processor = ""
    if shutil.which("lscpu"):
        text = subprocess.run(["lscpu"], capture_output=True, text=True).stdout
        processor = ", ".join(" ".join(line.split()[2:]) for line in text.splitlines() if line.startswith("Model name"))
    if same:
        costs.append("\nLayer II frames identical to those of the build before: %d of %d signals and rates." % (sum(same), len(same)))
    report = "## Beside ODR-AudioEnc, %s %s\n\n%s\n\n%s\n" % (platform.machine(), processor, "\n".join(quality), "\n".join(costs))
    print(report)
    if args.report:
        args.report.write_text(report, encoding="utf-8")
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
