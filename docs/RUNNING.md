# Running the encoder service

`synwave-encoderd` runs two independent paths, one frame every 24 ms. It is a simulation on a computer: nothing is transmitted, and there is no audio codec here.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
build/synwave-encoderd --config docs/examples/encoderd.conf --check
build/synwave-encoderd --config docs/examples/encoderd.conf
```

The settings are explained in `docs/examples/encoderd.conf`. Relative paths start at the folder of that file.

## DAB+ path

- `source = silence`: the service builds the audio super frames itself. **The audio is silence** (no sound is coded in this mode), but the programme associated data is real: the dynamic label with DL Plus from `pad_file`, and a MOT slideshow from `slides_dir`.
- `source = aac`: the audio of `dab_input` (any input, or `fm` for the audio of the FM path) is coded with the AAC LC encoder of this repository (`docs/CODEC_STAGES.md`, with its limits and the patent note), with the same dynamic label and slideshow. Without SBR, stereo wants `bitrate_kbps = 96` or more; `sbr = on` (off unless set) codes HE-AAC for about 32 to 80 kbit/s, checked with software decoders only. PAD is left out of an access unit when it would take more than half of it.
- `source = external`: an external DAB+ encoder writes the super frames (`docs/examples/external_encoder.conf`). No PAD of this service is inserted into them. A program that ends is started again after two seconds.

`pad_file` is read again when it changes, so another program can update the label while the service runs. The pictures of `slides_dir` (`.jpg`, `.jpeg`, `.png`, at most 51200 bytes each) are sent in the order of their names, again and again; a file that is not a picture or is too large is counted in `slides_refused`. `state_file` keeps the next MOT transport identifier across restarts, so a receiver does not mistake a new picture for an old one. The slideshow needs variable size X-PAD, and the multiplexer has to signal it (`slideshow = on` in SYNWAVE-MUX).

The logical frames go to `superframe_file` (read by SYNWAVE-MUX as `input.N = file:...`) and, with `edi_connect`, as EDI over TCP to the multiplexer (`input.N = tcp:...`). The connection is retried without blocking; while it is down only the newest frames are kept.

## FM path

`fm_input` (48 kHz PCM from one of the audio inputs below) goes through the multiband processor into `fm_output_file`: raw 32-bit floats, two channels at 192 kHz with pre-emphasis. When audio is missing the processor gets silence (`starved_frames`). Clock differences of a live source are the job of SYNWAVE-MEDIA.

## Audio inputs

`fm_input` and `dab_input` take the same kinds of value; `_format` (`s16`, `s24`, `f32`) and `_channels` (1 or 2) describe raw PCM, always at 48 kHz.

| Value | Audio |
|---|---|
| `file:NAME` | A WAV file, or raw PCM, played in a loop (at most 256 MB). |
| `tcp:address:port` | Raw PCM from whoever connects. |
| `rtp:address:port` | RTP with L16 or L24, unicast or multicast. Packets are put back in order; lost ones are counted, not made up. |
| `http://host:port/path` | An Icecast style stream, without TLS or redirections. It needs `_decoder`, a program of yours that reads the stream and writes raw PCM. |
| `command:...` | A program of yours that writes raw PCM. |

No decoder is included. `command:` and `_decoder` run through the shell and need Linux, so only the operator of the machine should be able to write the configuration file.

`dab_input` needs `source = external` and Linux: the external encoder is given 16-bit PCM on its standard input. `dab_input = fm` gives it the audio of `fm_input`. The encoder of this repository does not code audio.

The dynamic label is the title of an `http` stream, else the first line of `dls_file`, else the text of `pad_file`; `label_out_file` writes the label that is on for another program.

## Checking the output

Point the multiplexer at this service and check its ETI, EDI or I/Q files with etisnoop, dablin or welle-cli (see the running guide of SYNWAVE-MUX). The dynamic label and the slideshow have not been tried with any receiver.

## Stop, supervision and state

SIGINT or SIGTERM stops the service after the frame in hand; output files stay complete. The status file is one line of JSON, replaced in one step, so another program can read it at any moment. Run it under a supervisor that starts it again if it ends (for example systemd with `Restart=always`).
