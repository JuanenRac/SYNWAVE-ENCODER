#!/usr/bin/env python3
# =============================================================================
# SYNWAVE - tools/live_check.py
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
"""Live inputs, EDI outputs and programme data, in real time, checked with programs that did not make them.

Simulated signals over the loopback address; nothing is transmitted. Three chains of about 20 s each, all synwave-encoderd
into synwave-muxd (SYNWAVE-MUX) into an ETI(NI) file, which the software receiver of SYNWAVE-TOOLS and dablin decode:

1. an AES67 stream of FFmpeg (RTP, L24, described by its SDP file), EDI out as UDP with PFT and Reed-Solomon, a label in
   EBU Latin with accented letters and a picture with category and link;
2. the sound card input (arecord on a virtual sound card, into which aplay plays a tone), EDI out as DSTI over TCP with
   time stamps; the silence after the tone must be reported;
3. EDI as UDP read by the EDI analyzer of SYNWAVE-TOOLS.

Usage: python3 tools/live_check.py build/synwave-encoderd path/to/synwave-muxd path/to/SYNWAVE-TOOLS
"""

import concurrent.futures
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import time
import wave
import zlib

import numpy as np

RATE = 48000
FRAMES = 750  # 18 s of 24 ms
LABEL = "Señal en directo: café, niño y 5 €"

MULTIPLEX = """[ensemble]
id = 4FFF
label = SYNWAVE Lab
short_label = SYNWAVE
alarm = off

[subchannel 1]
bitrate_kbps = 128
level = 3

[service 4001]
label = Live Input
short_label = Live
component = 1 dab+
slideshow = on
"""


def png():
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    rows = b"".join(b"\x00" + bytes((x * 3) & 255 for x in range(64 * 3)) for _ in range(48))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 48, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


class Chain:
    """muxd listening, then encoderd feeding it."""

    def __init__(self, folder, encoderd, muxd, source, encoder_conf):
        self.folder = folder
        (folder / "multiplex.conf").write_text(MULTIPLEX, encoding="utf-8")
        (folder / "muxd.conf").write_text(
            "multiplex_file = multiplex.conf\ninput.1 = %s\neti_file = out.eti\nstatus_file = mux.json\nmax_frames = %d\n"
            % (source, FRAMES + 60), encoding="utf-8")
        (folder / "encoderd.conf").write_text(
            encoder_conf + "bitrate_kbps = 128\nsubchannel_id = 1\nstatus_file = encoder.json\nstatus_interval_ms = 200\n"
            "max_frames = %d\n" % FRAMES, encoding="utf-8")
        self.encoderd, self.muxd = encoderd, muxd

    def run(self):
        mux = subprocess.Popen([self.muxd, "--config", str(self.folder / "muxd.conf")])
        time.sleep(0.5)
        try:
            subprocess.run([self.encoderd, "--config", str(self.folder / "encoderd.conf")], check=True, timeout=90)
            mux.wait(timeout=60)
        finally:
            if mux.poll() is None:
                mux.kill()
        if mux.returncode != 0:
            raise RuntimeError("synwave-muxd ended with %s" % mux.returncode)
        return json.loads((self.folder / "encoder.json").read_text(encoding="utf-8"))


def receive(folder, tools, data):
    out = folder / "received"
    done = subprocess.run([sys.executable, "-m", "synwave_tools.receiver", str(data), "--service", "4001", "--wav",
                           str(folder / "received.wav"), "--out", str(out), "--json"], capture_output=True, timeout=600,
                          env={**os.environ, "PYTHONPATH": str(tools / "src")})
    print(done.stdout.decode(errors="replace")[:2500], done.stderr.decode(errors="replace")[-1500:])
    with wave.open(str(folder / "received.wav")) as sound:
        pcm = np.frombuffer(sound.readframes(sound.getnframes()), "<i2").reshape(-1, sound.getnchannels()) / 32768
    return pcm, out


def dablin(eti):
    run = subprocess.run(["dablin", "-f", "eti", "-s", "0x4001", "-p", str(eti)], capture_output=True, timeout=300)
    print(run.stderr.decode(errors="replace")[-2500:])
    return np.frombuffer(run.stdout[:len(run.stdout) // 8 * 8], "<f4").reshape(-1, 2).astype(np.float64)


def tone(x, hz):
    t = np.arange(len(x)) / RATE
    return 2 * abs(np.dot(x, np.exp(-2j * np.pi * hz * t))) / len(x)


def aes67(folder, encoderd, muxd, tools, expect):
    (folder / "slides").mkdir()
    (folder / "slides" / "cover.png").write_bytes(png())
    (folder / "slides" / "cover.png.params").write_text(
        "category = 1\nslide = 1\ncategory_title = Now\nclick_url = https://example.org/now\n", encoding="utf-8")
    (folder / "pad.conf").write_text("subfield_bytes = 32\nsubfields = 4\ncharset = ebu\ntext = %s\n" % LABEL, encoding="utf-8")
    sender = subprocess.Popen(
        ["ffmpeg", "-loglevel", "error", "-re", "-f", "lavfi", "-i", "sine=frequency=1000:sample_rate=48000:duration=60",
         "-ac", "2", "-af", "volume=3", "-c:a", "pcm_s24be", "-payload_type", "97", "-sdp_file", str(folder / "stream.sdp"),
         "-f", "rtp", "rtp://127.0.0.1:5004?pkt_size=300"])
    try:
        for _ in range(100):
            if (folder / "stream.sdp").exists() and "rtpmap" in (folder / "stream.sdp").read_text():
                break
            time.sleep(0.1)
        print((folder / "stream.sdp").read_text())
        status = Chain(folder, encoderd, muxd, "udp:127.0.0.1:9105",
                       "source = aac\ndab_input = sdp:stream.sdp\npad_file = pad.conf\nslides_dir = slides\n"
                       "edi_udp = 127.0.0.1:9105\nedi_pft = on\nedi_fec = 2\nedi_mtu = 500\n").run()
    finally:
        sender.kill()
        sender.wait()
    print(json.dumps(status))
    level = status["dab"]["input"]
    expect("AES67: drift buffer in use", "drift_ppm" in level and abs(level["drift_ppm"]) < 500, str(level))
    expect("AES67: no loss, no overrun", level["lost_packets"] == 0 and level["overruns"] == 0, str(level))
    expect("AES67: not silent", status["dab"]["level"]["silent"] is False, str(status["dab"]["level"]))
    pcm, out = receive(folder, tools, folder / "out.eti")
    middle = pcm[4 * RATE:-4 * RATE, 0]
    expect("receiver: the tone came through", len(middle) > 4 * RATE and tone(middle[:RATE], 1000) > 0.2,
           "%.1f s, %.3f" % (len(pcm) / RATE, tone(middle[:RATE], 1000) if len(middle) >= RATE else 0))
    labels = (out / "dls.txt").read_text(encoding="utf-8") if (out / "dls.txt").exists() else ""
    expect("receiver: the EBU Latin label", LABEL in labels, repr(labels[:300]))
    pictures = [p for p in out.iterdir() if p.suffix == ".png"]
    expect("receiver: the picture", any(p.read_bytes() == png() for p in pictures), str(pictures))
    theirs = dablin(folder / "out.eti")
    middle = theirs[4 * RATE:5 * RATE, 0]
    expect("dablin: the tone came through", len(middle) == RATE and tone(middle, 1000) > 0.2, "%.1f s" % (len(theirs) / RATE))


def sound_card(folder, encoderd, muxd, tools, expect):
    # 8 s of a tone played into a virtual sound card (a PulseAudio null sink behind the ALSA device "pulse"); the service
    # records it back, with silence before and after.
    t = np.arange(RATE * 8) / RATE
    (folder / "tone.raw").write_bytes(np.repeat(np.round(16000 * np.sin(2 * np.pi * 440 * t)).astype("<i2"), 2).tobytes())
    player = None

    def play():
        time.sleep(2)
        return subprocess.Popen(["aplay", "-q", "-D", "pulse", "-t", "raw", "-f", "S16_LE", "-r", "48000",
                                 "-c", "2", str(folder / "tone.raw")])

    later = concurrent.futures.ThreadPoolExecutor(1).submit(play)
    try:
        status = Chain(folder, encoderd, muxd, "tcp:127.0.0.1:9106",
                       "source = aac\ndab_input = alsa:pulse\nsilence_after_s = 5\nedi_connect = 127.0.0.1:9106\n"
                       "edi_protocol = dsti\nedi_timestamp_ms = 500\n").run()
    finally:
        player = later.result()
        player.kill()
        player.wait()
    print(json.dumps(status))
    level = status["dab"]["input"]
    expect("ALSA: arecord runs without restarts", level["kind"] == "alsa" and level["restarts"] == 0, str(level))
    expect("ALSA: the drift buffer holds", level["overruns"] == 0 and abs(level["drift_ppm"]) < 500, str(level))
    expect("ALSA: silence after the tone is reported", status["dab"]["level"]["silent"] is True, str(status["dab"]["level"]))
    print((folder / "mux.json").read_text(encoding="utf-8"))
    theirs = dablin(folder / "out.eti")
    best = max((tone(theirs[at:at + RATE // 2, 0], 440) for at in range(0, len(theirs) - RATE // 2, RATE // 2)), default=0.0)
    expect("DSTI: dablin hears the tone the multiplexer took", best > 0.3 and np.abs(theirs[-RATE:]).max() < 0.01,
           "%.1f s, %.3f" % (len(theirs) / RATE, best))


def analyzer(folder, encoderd, muxd, tools, expect):
    (folder / "encoderd.conf").write_text(
        "source = silence\nbitrate_kbps = 64\nedi_udp = 127.0.0.1:9107\nedi_timestamp_ms = 100\nmax_frames = 250\n",
        encoding="utf-8")
    reader = subprocess.Popen([sys.executable, "-m", "synwave_tools.edi", "--listen", "127.0.0.1:9107", "--datagrams", "250",
                               "--timeout", "5", "--json"], stdout=subprocess.PIPE,
                              env={**os.environ, "PYTHONPATH": str(tools / "src")})
    time.sleep(1)
    subprocess.run([encoderd, "--config", str(folder / "encoderd.conf")], check=True, timeout=60)
    report = json.loads(reader.communicate(timeout=60)[0])
    print(json.dumps(report)[:2500])
    # A contribution stream has no FIC: the analyzer says so, and that is all it may say.
    other = [i for i in report["issues"] if i["code"] not in
             ("no-ensemble-information", "no-ensemble-label", "no-services", "sub-channel-not-described")]
    carried = report["transport"]
    expect("EDI analyzer: 250 stamped packets, none lost or damaged",
           not other and carried["af_packets"] == 250 and carried["af_packets_lost"] == 0 and report["time"]["stamped_frames"] == 250,
           str(other or carried))


def main():
    encoderd, muxd, tools = (pathlib.Path(p).resolve() for p in sys.argv[1:4])
    failures = []

    def expect(what, good, detail=""):
        print("%s %s %s" % ("ok  " if good else "FAIL", what, detail), flush=True)
        if not good:
            failures.append(what)

    for check in (aes67, sound_card, analyzer):
        print("==", check.__name__, flush=True)
        with tempfile.TemporaryDirectory() as name:
            check(pathlib.Path(name), str(encoderd), str(muxd), tools, expect)
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
