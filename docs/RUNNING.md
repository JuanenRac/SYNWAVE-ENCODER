# Running the encoder service

`synwave-encoderd` runs two independent paths, one frame every 24 ms. It runs on a computer: nothing is transmitted, and it has not run on SYNWAVE hardware.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
build/synwave-encoderd --config docs/examples/encoderd.conf --check
build/synwave-encoderd --config docs/examples/encoderd.conf
```

The settings are explained in `docs/examples/encoderd.conf`. Relative paths start at the folder of that file.

## DAB+ path

- `source = silence`: the service builds the audio super frames itself. **The audio is silence** (no sound is coded in this mode), but the programme associated data is real: the dynamic label with DL Plus from `pad_file`, and a MOT slideshow from `slides_dir`.
- `source = aac`: the audio of `dab_input` (any input, or `fm` for the audio of the FM path) is coded with the AAC LC encoder of this repository (`docs/CODEC_STAGES.md`, with its limits and the patent note), with the same dynamic label and slideshow. Without SBR, stereo wants `bitrate_kbps = 96` or more; `sbr = on` (off unless set) codes HE-AAC for about 32 to 80 kbit/s, checked with software decoders only. At 48 kbit/s and below SBR is used whatever `sbr` says, silent audio included; with SBR, `ps = on` (off unless set, stereo only) codes HE-AAC v2 (parametric stereo) for about 24 to 48 kbit/s. PAD is left out of an access unit when it would take more than half of it.
- `source = mp2`: classic DAB. The audio of `dab_input` is coded as MPEG Layer II with the encoder of this repository (`bitrate_kbps` 32 to 192 in one channel; 64, or 96 to 192, in two channels: stereo, joint stereo or dual mono by `channel_mode`), with the same dynamic label and slideshow and the scale factor CRC that DAB adds. `mp2_sample_rate = 24000` gives frames of 48 ms with half the audio bandwidth. The multiplexer must signal the component as `dab`, not `dab+`. PAD is left out of a frame when it would take more than half of it.
- `channel_mode`, `dab_sample_rate` (48000 or 32000, `source = aac` or `silence`) and `dab_input_downmix` choose how the channels are coded; a combination that cannot be coded is refused with its reason (`docs/SUPPORT_MATRIX.md`).
- `source = external`: an external DAB+ encoder writes the super frames (`docs/examples/external_encoder.conf`). No PAD of this service is inserted into them. A program that ends is started again after two seconds.

- `tns`, `sbr_harmonics`, `sbr_transients`, `sbr_coupling` and `ps_phase` (each off unless set, `source = aac`): optional coding tools, described in `docs/CODEC_STAGES.md`.

`pad_file` is read again when it changes, so another program can update the label while the service runs. The pictures of `slides_dir` are described under Label and slideshow below; a file that is not a picture or is too large is counted in `slides_refused`. `state_file` keeps the next MOT transport identifier across restarts, so a receiver does not mistake a new picture for an old one. The slideshow needs variable size X-PAD, and the multiplexer has to signal it (`slideshow = on` in SYNWAVE-MUX).

The logical frames go to `superframe_file` (read by SYNWAVE-MUX as `input.N = file:...`) and as EDI to the multiplexer, to at most four addresses (see EDI output).

## EDI output

| Key | Meaning |
|---|---|
| `edi_connect = address:port` | EDI over TCP (`input.N = tcp:...` in SYNWAVE-MUX). The connection is retried without blocking; while it is down only the newest frames are kept. May be repeated. |
| `edi_udp = address:port` | EDI over UDP, unicast or multicast (`input.N = udp:...`). May be repeated. |
| `edi_protocol = deti` or `dsti` | `deti` (default) carries the items of a multiplex; `dsti` those of a single stream (STI-D), the form a contribution from an audio encoder usually takes. |
| `edi_pft = on` | UDP only: the packets are cut into PFT fragments of at most `edi_mtu` bytes (1400). |
| `edi_fec = 0` to `5` | With PFT: Reed-Solomon bytes so that this many lost fragments of a packet can be restored. |
| `edi_timestamp_ms = N` | Time stamps N milliseconds ahead of the clock of the computer, which must be synchronised. Without the key no time stamp is sent. `edi_tai_utc` (37) is the number of seconds between TAI and UTC. |

## FM path

`fm_input` (48 kHz PCM from one of the audio inputs below) goes through the multiband processor into `fm_output_file`: raw 32-bit floats, two channels at 192 kHz with pre-emphasis. When audio is missing the processor gets silence (`starved_frames`). The status file gives the meters of the processor as `fm.processor`: preset, pre-emphasis, latency, chain in use, input and output peaks, gain of the level controls, reduction of each band and of the pre-emphasis boost, share of clipped samples and count of non-finite input samples; it is `null` without the FM path.

## Audio inputs

`fm_input` and `dab_input` take the same kinds of value; `_format` (`s16`, `s24`, `f32`) and `_channels` (1 or 2) describe raw PCM, at 48 kHz. A file input may be at any rate from 8000 to 192000 Hz when its `_resample` is `on` (off by default): the whole file is converted to 48 kHz when it is opened. A WAV file says its own rate; a raw one needs `_rate`.

| Value | Audio |
|---|---|
| `file:NAME` | A WAV file, or raw PCM, played in a loop (at most 256 MB). |
| `tcp:address:port` | Raw PCM from whoever connects. |
| `rtp:address:port` | RTP with L16 or L24, unicast or multicast. Packets are put back in order; lost ones are counted, not made up. |
| `sdp:NAME` | An AES67 (or other L16 / L24 at 48 kHz) stream described by an SDP file: address, port, payload type, sample size and 1 to 8 channels. `_pair = N` takes channels N and N+1. |
| `alsa:DEVICE` | A sound card, USB or other, for example `alsa:default` or `alsa:plughw:CARD=Device`. It needs `arecord` (package `alsa-utils`) and Linux; `arecord -L` lists the devices. |
| `http://host:port/path` | An Icecast style stream, without TLS. A redirection is followed (at most five) to an address of the internet or to the configured host, never to another machine of your own network or of this computer. It needs `_decoder`, a program of yours that reads the stream and writes raw PCM. |
| `gst:PIPELINE` or `gst:URI` | A GStreamer pipeline, without its sink (conversion to PCM and the output are added), or one address for `uridecodebin`. Needs `gst-launch-1.0` and the plugins of the pipeline. |
| `vlc:LOCATION` | Anything VLC plays: a file, `http`, `https`, HLS, `rtsp`, `srt` and more. Needs `cvlc`, which refuses to run as root. |
| `jack:CLIENT` | A JACK client of that name with `_channels` input ports, which you connect (`jack_connect`, or a patchbay). Needs a running JACK server and GStreamer with its JACK plugin; PipeWire serves too. |
| `command:...` | A program of yours that writes raw PCM. |
| `test:...` | A test signal made by the service at -18 dBFS peak (`_gain_db` moves it): `test:tone` (1000 Hz) or `test:tone:HZ`, `test:sweep` (20 Hz to 20 kHz in 10 s), `test:noise` (white) and `test:channels` (a second of 1 kHz on the left alone, then one of 440 Hz on the right alone). |

No decoder of compressed audio is included, and GStreamer, VLC and JACK are programs of their own that SYNWAVE neither contains nor links. Every word of a `gst:` or `vlc:` value reaches its program as one argument (no quote characters, no shell syntax). Titles of a stream are not read from `gst:` or `vlc:`. `command:` and `_decoder` run through the shell and need Linux, so only the operator of the machine should be able to write the configuration file.

`dab_input` needs `source = aac` or `source = mp2` (the encoders of this repository) or `source = external`, where the external encoder is given 16-bit PCM on its standard input (Linux). `dab_input = fm` gives it the audio of `fm_input`.

Other keys of each input: `_gain_db` (-24 to 24), `_interface` (address of the network port for RTP and AES67 multicast).

### Backup source

`fm_input_backup` or `dab_input_backup` names a second source, of any of the kinds above, with the same raw format settings. It takes over when the first one has given nothing or only silence for `_backup_after_s` seconds (10), and the first is taken back once it has had sound for `_backup_return_s` seconds (5; 0: at once). A file or a test signal as backup starts when it is needed, a file from its beginning; a live backup is read all the time. The status file gives `input.backup` with `active` and `switches`, and the meters show what goes out. There is none unless one is named.

### Clock drift

A sound card or a sender on the network runs on its own clock. For `alsa:`, `rtp:`, `sdp:`, `http:`, `jack:`, `gst:` and `vlc:` with a network address the audio goes through a buffer whose level is held at `_buffer_ms` (100; 200 for `gst:`; 500 for `http:` and `vlc:`) by resampling up to 500 ppm faster or slower, so nothing has to be dropped or repeated while the clocks differ. `_drift = on` or `off` changes the choice. The status file gives `drift_ppm`, `buffer_ms`, `underruns`, `overruns` and `drift_alarm` (the difference is larger than what can be corrected). The clock that an AES67 description names (PTP) is not followed.

### A loaded computer

`command:`, `vlc:` with a file, and `tcp:` inputs are held back by the service rather than resampled. `_prefill` (`auto`: on for `command:` and `vlc:`; `on`; `off`) keeps audio until `_buffer_ms` (200) of it wait, at the start and after running dry: a program or a sender that comes late then leaves no gap, at the price of that delay. The status file gives `starved_frames` and, with a prefill, `underruns`. On Linux the pipe from a program holds some seconds of audio and `arecord` keeps half a second. If the service itself is kept waiting, give it a higher priority where you start it (`Nice=-10`, or `CPUSchedulingPolicy=rr`, in its systemd unit); raise `_buffer_ms` for a network source that arrives in bursts.

### Levels and silence

Each path has a VU meter on the audio it codes or processes, after the input gain. The status file holds it as `level`; `levels_file` holds only the meters and is written every `levels_interval_ms` (100 ms):

```json
{"service":"synwave-encoderd","frames":1234,
 "dab":{"peak_dbfs":[-6.0,-6.2],"rms_dbfs":[-14.1,-14.3],"hold_dbfs":[-3.1,-3.0],"clip":[false,false],"clip_samples":0,"silent":false,"silent_s":0},
 "fm":null}
```

Values are left and right in dBFS, -120.0 for digital silence. `peak_dbfs` and `rms_dbfs` cover the last 312 ms (RMS of a full scale sine is -3.0), `hold_dbfs` keeps the highest peak for 2 s, `clip` stays true for 2 s after a sample at full scale and `clip_samples` counts them since the start. A path without audio is `null`. `synwave-encoderd --config FILE --meter` draws the same as bars on the terminal. A path is reported as `silent` when every sample has stayed under `silence_threshold_db` (-60) for `silence_after_s` seconds (30; 0 switches it off). With `silence_exit = on` the service then ends with exit code 3, for a supervisor to act on.

With `stereo_alarm_after_s` (0: off) each meter also carries `stereo_fault`: `left_silent`, `right_silent` or `out_of_phase` once that has lasted so long, `null` otherwise. Out of phase means that the two sides are so nearly opposite that a mono receiver would hear next to nothing.

## Label and slideshow

The dynamic label is the title of an `http` stream, else what `dls_file` says, else the text of `pad_file`. `dls_file` holds lines `artist = ...`, `title = ...` or `text = ...`, a `StreamTitle='...';` block or one line `Artist - Title` (these get DL Plus tags), and `clear = on` removes the label. With `labels_file` (one label a line) those lines take turns with it, each for `label_seconds` (15). `charset = ebu` in `pad_file` sends the label in EBU Latin, one byte a character; a character it lacks is replaced by a similar one or `?`. `label_out_file` writes the label that is on for another program.

`slides_dir` is watched: a picture that is new or has changed is sent first, the others follow in the order of their names, round and round. Pictures are JPEG or PNG of at most 51200 bytes and are sent as they are; one that is not yet complete waits. With `slide_fit = on` (off unless set) a larger picture is made to fit instead: scaled down to 320 x 240 at most, keeping its shape, and recompressed as JPEG of at most 51200 bytes, outside the audio path (the folder may then hold files of up to 16 MiB and 25 million pixels). That needs a build with libjpeg and libpng (`libjpeg-dev`, `libpng-dev`); the service refuses the key otherwise. `subfields = 2` to `4` in `pad_file` puts several data sub-fields in each X-PAD field, which leaves less room for audio and sends the label and pictures sooner. `slide_seconds` leaves at least that time between two pictures and `slide_delete = on` removes each picture from the folder once it is queued. A file `NAME.params` beside a picture (for example `cover.jpg.params`) can give `category` and `slide` (1 to 255), `category_title`, `click_url` and `location_url`.

The PAD of this service goes into its own super frames only: nothing can be added to those of an external encoder.

## Checking the output

Point the multiplexer at this service and check its ETI, EDI or I/Q files with etisnoop, dablin or welle-cli (see the running guide of SYNWAVE-MUX). The dynamic label and the slideshow have been read back with the software receiver of SYNWAVE-TOOLS, not with a radio.

## Stop, supervision and state

SIGINT or SIGTERM stops the service after the frame in hand; output files stay complete. The status file is one line of JSON, replaced in one step, so another program can read it at any moment. Run it under a supervisor that starts it again if it ends (for example systemd with `Restart=always`).
