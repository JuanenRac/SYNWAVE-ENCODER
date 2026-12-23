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

- `source = silence`: the service builds the audio super frames itself. **The audio is silence** (the encoder of this repository cannot code sound yet), but the programme associated data is real: the dynamic label with DL Plus from `pad_file`, and a MOT slideshow from `slides_dir`.
- `source = external`: an external DAB+ encoder writes the super frames (`docs/examples/external_encoder.conf`). No PAD of this service is inserted into them. A program that ends is started again after two seconds.

`pad_file` is read again when it changes, so another program can update the label while the service runs. The pictures of `slides_dir` (`.jpg`, `.jpeg`, `.png`, at most 51200 bytes each) are sent in the order of their names, again and again; a file that is not a picture or is too large is counted in `slides_refused`. `state_file` keeps the next MOT transport identifier across restarts, so a receiver does not mistake a new picture for an old one. The slideshow needs variable size X-PAD, and the multiplexer has to signal it (`slideshow = on` in SYNWAVE-MUX).

The logical frames go to `superframe_file` (read by SYNWAVE-MUX as `input.N = file:...`) and, with `edi_connect`, as EDI over TCP to the multiplexer (`input.N = tcp:...`). The connection is retried without blocking; while it is down only the newest frames are kept.

## FM path

`fm_input` (48 kHz PCM from a looped file or from whoever connects to the TCP port) goes through the multiband processor into `fm_output_file`: raw 32-bit floats, two channels at 192 kHz with pre-emphasis. The input is not paced by the sender: when audio is missing the processor gets silence (`starved_frames`). Clock differences of a live source are the job of SYNWAVE-MEDIA.

## Checking the output

Point the multiplexer at this service and check its ETI, EDI or I/Q files with etisnoop, dablin or welle-cli (see the running guide of SYNWAVE-MUX). The dynamic label and the slideshow have not been tried with any receiver.

## Stop, supervision and state

SIGINT or SIGTERM stops the service after the frame in hand; output files stay complete. The status file is one line of JSON, replaced in one step, so another program can read it at any moment. Run it under a supervisor that starts it again if it ends (for example systemd with `Restart=always`).
