# DAB+ audio coding: what exists and what does not

DAB+ audio is AAC, usually as HE-AAC v2, with a transform of 960 samples, carried in audio super frames (ETSI TS 102 563).
SYNWAVE-ENCODER has two ways to get coded audio: **an AAC LC encoder of its own** and an input for an external encoder.

## The encoder of its own

`include/synwave/aac_encoder.hpp` codes AAC LC: 48 or 32 kHz, mono or stereo, super frames of 8 to 192 kbit/s. It has long,
start, short and stop windows, mid/side stereo per band, a simple masking model and one loop for the six (or four) access
units of a super frame, so the bytes go where the audio needs them. PAD data goes in front of each access unit.

`psy_model` (`--psy-model`) chooses how the noise is shared out. `improved`, the default, lets the masking fall faster towards
higher frequencies, gives each band back the energy that coarse quantisation takes or adds (by moving its scale factor) and,
from 24 to under 32 kbit/s a channel, starts the SBR band lower. `classic` is the first model. Both were compared with
`tools/compare_references.py` only: by figures, not by ear.

`tuned` is a further model, **off unless asked for**, for AAC, HE-AAC, HE-AAC v2 and Layer II at 48 kHz. By the same
measure it is closer to the source (the CHANGELOG has the figures); nobody has listened to it. With parametric stereo it
gives each frequency bin of the down-mix the mean power of the two channels, so opposite phase does not cancel, describes
twenty bands from 40 kbit/s and delays the down-mix by 512 samples.

**AAC LC is the default** and wants higher bit rates than a usual DAB+ service: about 96 kbit/s or more for stereo. It
accepts lower rates and narrows the audio bandwidth.

**HE-AAC (spectral band replication) is there too: off unless asked for above 48 kbit/s, always used at 48 kbit/s and below.** The core then codes the audio below a crossover
(5.6 to 8.25 kHz, by the bit rate) at 24 kHz, and `sbr_encoder.hpp` describes the band above it (up to 15.4 to 18.4 kHz):
one or four envelopes a frame, noise floors and inverse filtering, the two channels apart. It is meant for about 32 to
80 kbit/s. Channel coupling, added sinusoids and a time grid that follows attacks are options, see below. With 32 kHz audio the core runs at 16 kHz. A super frame whose description of the
high band does not fit is sent without it.

**Parametric stereo (HE-AAC v2) is there as well, off unless asked for**, and only with SBR and a stereo programme.
`ps_encoder.hpp` mixes the two channels down to one, which the core and SBR code, and describes the stereo image once a
frame: the intensity difference and the coherence of the channels in ten bands, inside the SBR data. It is meant for about
24 to 48 kbit/s. The down-mix is scaled to keep the energy of the two channels; unless `ps_phase` is on no phase parameters are sent, so what is in
opposite phase in the two channels cancels out. It is a description of the image, not the two channels: the waveform of
each is not kept.

### Optional coding tools

All are **off unless asked for**; with them off the output is the same byte for byte. Each was checked only with libfaad2
(`tools/tools_check.py`), not by ear and not with a receiver.

| Service key | `synwave-aacenc` | What it does |
|---|---|---|
| `tns = on` | `--tns on` | Temporal noise shaping in long windows: the quantisation noise follows the shape in time of the signal. |
| `sbr_harmonics = on` | `--sbr-harmonics on` | Adds a sinusoid where the high band has one strong tone that the copy of the low band misses. |
| `sbr_transients = on` | `--sbr-transients on` | A frame with an attack gets envelope borders at the attack. |
| `sbr_coupling = on` | `--sbr-coupling on` | Sends the two channels of the high band as level and balance. Stereo without parametric stereo. |
| `ps_phase = on` | `--ps-phase on` | HE-AAC v2 also sends the phase between the channels, in twenty bands with the aligned down-mix. Needs `ps = on`. |

They need `source = aac`. The SBR ones need SBR (`sbr = on`, or 48 kbit/s and below).

**The rule of low bit rates:** at 48 kbit/s and below every DAB+ super frame that the encoder or the service makes has SBR,
whatever `sbr` says, so these streams are never plain AAC LC. The lowest rates that do not fit (stereo at 8 kbit/s and
48 kHz, parametric stereo under 16 kbit/s) are refused. The rates that fit are not all worth using: under about 24 kbit/s
the sound is poor.

In the service: `source = aac`, `bitrate_kbps`, `sbr` and `ps` (both `off` unless set) and `dab_input` (any input of the
service, or `fm`).
The service takes 48 kHz; a file input at another rate is converted when its `_resample` is `on`.
To build without the encoder: `cmake -DSYNWAVE_AAC_ENCODER=OFF`. Offline, from raw 16 bit PCM:

```sh
build/synwave-aacenc --bitrate 128 --channels 2 --in audio.raw --out programme.dabp
build/synwave-aacenc --bitrate 64 --sbr on --channels 2 --in audio.raw --out programme.dabp
build/synwave-aacenc --bitrate 40 --sbr on --ps on --channels 2 --in audio.raw --out programme.dabp
```

### How it is checked

- `tools/derive_aac_tables.py` establishes the Huffman code books of ISO/IEC 14496-3 by observing libfaad2 as a black box
  (no code of any decoder or encoder was read), checks that each is a complete prefix code and, in CI, that
  `include/synwave/aac_tables.hpp` still matches.
- `tools/codec_quality.py` codes generated signals (tones, a sweep, pink noise, clicks, a voice-like tone), decodes them with
  FFmpeg and measures signal to noise ratio, segmental SNR and a weighted noise-to-mask figure. The table is in the summary
  of each run of the "AAC encoder" workflow. These are objective figures, **not a listening test**.
- `tools/derive_sbr_tables.py` does the same for the two SBR code books that are used (envelope differences in steps of
  1.5 dB, and noise differences), again with libfaad2 as a black box.
- `tools/tools_check.py` switches each optional coding tool on, decodes with libfaad2 and checks the thing the tool is for.
- `tools/sbr_check.py` codes generated signals with SBR and decodes them with libfaad2: below the crossover it compares the
  waveform, above it the energy in bands of 750 Hz, and the timing of both halves. **Not a listening test.** With broad
  signals the level above the crossover comes back within about 1 dB; with hits over steady tones the decoder gives it
  about 2.5 dB lower, and where the low band is little more than a few pure tones under a noisy high band, several dB lower (the
  limiter of the decoder, left as it is by default).
- `tools/derive_ps_tables.py` does the same for the two parametric stereo code books that are used (coarse intensity
  differences and coherence).
- `tools/compare_references.py` codes generated signals with the encoders of this repository and with reference encoders
  (FFmpeg for AAC LC and Layer II; fdkaac, with the FDK library, for AAC LC, and for HE-AAC and HE-AAC v2 only with a full
  build of that library, which the Ubuntu package of the CI runner is not), decodes all of them
  with the same decoders and tables the log spectral distance, the error of the level difference between the channels and,
  for waveform coders, the segmental SNR. Limits apply to our encoders only; the reference figures are there to be read
  beside them. These are objective figures, **not a listening test**. The reference encoders are test tools only: no code
  of them is in SYNWAVE.
- `tools/chain_check.py` sends two tones through the service, the multiplexer of SYNWAVE-MUX and an ETI(NI) file into the
  dablin receiver, which must give the tones back and report no damaged data, with AAC LC, with HE-AAC, where a band of
  noise above the crossover must come back too, with HE-AAC v2, where each tone must come back on its side, and with
  Layer II. This is a software receiver, not a radio.
- The same workflow runs ten encoders at once on an ARM64 runner. That runner is not a Compute Module 5.

Figures of one run of `compare_references.py`, with the full FDK library 2.0.3 built as a test program (mean log spectral
distance over the generated signals, dB, lower is closer):

| Mode | kbit/s | SYNWAVE | FDK | FFmpeg |
|---|---|---|---|---|
| AAC LC | 128 | 1.05 | 0.30 | 0.56 |
| HE-AAC | 64 | 1.52 | 0.67 | - |
| HE-AAC | 48 | 1.93 | 0.83 | - |
| HE-AAC v2 | 48 | 6.34 | 5.29 | - |
| HE-AAC v2 | 32 | 6.77 | 5.40 | - |
| Layer II | 192 | 1.01 | - | 0.95 |
| Layer II | 128 | 1.91 | - | 1.69 |

The encoders of this repository are behind the references in every mode, clearly so in AAC and HE-AAC. The CI runner has
no FDK library with HE-AAC, so CI repeats only the AAC LC and Layer II comparisons with a reference.

**Not checked:** no listening test, no comparison by ear with another encoder, no DAB+ receiver, no run on a Compute Module 5.
The masking models, the block switching thresholds and every choice of the SBR and parametric stereo descriptions are a
first choice, not tuned by listening.

### Processor time

One encoder of one programme, on one core of an AMD Ryzen 5 7520U (GCC, Release), as times faster than real time with a test
signal of tones, noise, hits and a voice-like sound:

| Mode | kbit/s | times real time |
|---|---|---|
| AAC LC stereo | 128 | 20 |
| HE-AAC stereo | 64 | 41 |
| HE-AAC stereo | 48 | 55 |
| HE-AAC v2 | 48 | 63 |
| HE-AAC v2 | 32 | 75 |

An ARM core is slower than that one, and how many encoders a board carries also depends on what else runs on it. The "AAC
encoder" workflow reports the figures of a shared ARM64 runner, which is not the board of SYNWAVE. `tools/synwave_aacenc`
prints the figure (`realtime_factor`) of any run.

## An external encoder

A DAB+ encoder that you supply runs as a program of its own. There are two ways to connect it:

- **Super frames on standard output.** `include/synwave/external_encoder.hpp` runs the program and reads the DAB+ audio
  super frames that it writes. Every super frame is checked (Fire code, header, access unit CRCs and Reed-Solomon bytes)
  before it is accepted; damaged data is dropped, not repaired. It is off by default; see
  `docs/examples/external_encoder.conf`.
- **EDI.** An encoder that feeds a multiplexer, such as ODR-AudioEnc, sends its output as EDI with the STI-D profile
  (`DSTI`). It does not go through `synwave-encoderd`: point it at a network input of `synwave-muxd`, or name it as
  `tcp:ADDRESS:PORT` or `udp:ADDRESS:PORT` in the DAB chain settings of SYNWAVE-MUX. The multiplexer takes the data as it
  comes and does not check the super frames.

SYNWAVE includes, links and distributes no encoder: the licence and the patent terms of the program you use are yours to
check. ODR-AudioEnc, for example, mixes licences (Apache 2.0, LGPL, GPL and, for its HE-AAC part, the licence of the
Fraunhofer FDK AAC library, which grants no patent licence). No real encoder has been tried with either way, only stand-in
programs that code no audio.

## The codec interface

`include/synwave/codec.hpp` has an interface for a codec inside the program (`Codec`, `CodecCatalog`: PCM frames in,
access units out). `synwave::encoder::aac::AacLcCodec` (`synwave-aac-lc`) implements it, next to a test codec that is not
audio. The service uses the encoder directly, and there is no loader of plug-ins.

## What is here, and how it is checked

| Part | File | Checked by | Not checked |
|---|---|---|---|
| DAB+ audio super frame: header, Fire code, AU CRC, RS(120, 110), 8 to 192 kbit/s | `dabplus_superframe.hpp` | Known answers, polynomial checks, round trip, damaged input | No receiver or decoder outside this repository |
| Super frames from opaque access units | `dab_test_units.hpp` | Round trip, damaged input, the chain workflow of SYNWAVE-TOOLS | No AAC access unit of a real encoder |
| Layer II frame layer: header, frame sizes | `dab_mp2.hpp` | Known headers, every allowed combination | No receiver |
| Layer II audio coding, CRCs and PAD | `mp2_encoder.hpp`, `mp2_window.hpp` | Host tests; decoded and measured with FFmpeg; dablin | No listening, no receiver |
| Parametric stereo (HE-AAC v2) | `ps_encoder.hpp`, `ps_tables.hpp` | Host tests; decoded and measured with libfaad2; dablin; code books against libfaad2 | No listening, no receiver |
| Dynamic label and DL Plus in X-PAD | `dab_pad.hpp` | Known answer, read back as a receiver would | No receiver |
| MOT slideshow (header mode) | `mot.hpp` | Known answer of the header group, read back | No receiver; the multiplex must signal it |
| External DAB+ encoder input | `external_encoder.hpp` | A stand-in process | No real encoder |
| Access units of silence | `aac_stages.hpp` | Known answers, a syntax reader of the test | No AAC decoder |
| Filter bank: MDCT of 960 and 120, sine and Kaiser-Bessel derived windows, four window sequences, block switching | `aac_filterbank.hpp` | Against the definition and perfect reconstruction | No decoder; block switching thresholds not tuned by listening |
| Quantiser with a scale factor | `aac_stages.hpp` | Error of dequantised values | |
| AAC LC encoder | `aac_encoder.hpp`, `aac_tables.hpp` | Host tests; decoded and measured with FFmpeg; code books against libfaad2 | No listening, no receiver |
| SBR (HE-AAC) | `sbr_encoder.hpp`, `sbr_tables.hpp` | Host tests; decoded and measured with libfaad2; dablin; code books against libfaad2 | No listening, no receiver |

The test vectors are in the host tests (`tests/test_dabplus_superframe.cpp`, `tests/test_dab_pad.cpp`, `tests/test_mot.cpp`,
`tests/test_aac_stages.cpp`).

## Files of one sub-channel

`synwave-dabframes` makes and checks the files that SYNWAVE-MUX reads with `input.N = file:...`. It does not code audio itself (`synwave-aacenc` does): access
units are opaque bytes (a length of two bytes, high byte first, before each one).

```sh
build/synwave-dabframes test-units --bitrate 64 --superframes 50 --out units.bin
build/synwave-dabframes pack --bitrate 64 --in units.bin --out programme.dabp
build/synwave-dabframes check --bitrate 64 --in programme.dabp --out again.bin
build/synwave-dabframes mp2-test --bitrate 48 --mono --frames 250 --out test.mp2
build/synwave-dabframes mp2-check --bitrate 48 --in test.mp2
```

## Dynamic label and slideshow in these files

`silence` makes super frames of silent audio and `pack` takes coded access units; both put in the programme associated data
when one of these is given:

- `--pad FILE`: the X-PAD settings and a label (`docs/examples/pad.conf`). Without it: variable X-PAD, 16 byte
  sub-fields, UTF-8, DL Plus.
- `--metadata FILE`: what is playing, instead of that label (`docs/examples/now_playing.txt`): lines `artist = ...` and
  `title = ...` (or `text = ...`), the `StreamTitle='Artist - Title';` block of a stream, or one line `Artist - Title`.
  Text that is not UTF-8 is read as ISO Latin 1 and a label is cut at 128 bytes.
- `--slides DIR`: every `.jpg`, `.jpeg` and `.png` of the folder, at most 51200 bytes each, sent once in the order of
  their names. The run fails when the super frames are too few for them. The multiplexer has to signal the slideshow
  (`slideshow = on` in SYNWAVE-MUX).
- `--slides-fit`: with `--slides`, larger pictures are resized and recompressed as with `slide_fit = on`.

```sh
build/synwave-dabframes silence --bitrate 64 --superframes 100 --metadata now_playing.txt --slides pictures --out programme.dabp
build/synwave-dabframes test-units --bitrate 64 --superframes 4 --room 22 --out units.bin
build/synwave-dabframes pack --bitrate 64 --in units.bin --metadata now_playing.txt --out programme.dabp
```

For `pack`, the access units of each super frame must be short of its size by the largest PAD field (the sub-field plus 4
bytes, or 6 with short X-PAD) plus 2 bytes for every access unit: 22 bytes a unit with the settings above. The files are
made once from what the input files say at that moment; the running service (`synwave-encoderd`) is the one that reads a
label again when it changes.

## Layer II

Classic DAB audio is MPEG audio Layer II (ETSI TS 103 466). `include/synwave/mp2_encoder.hpp` codes it: 48 kHz (frames of
24 ms) or 24 kHz (48 ms), one channel, stereo, joint stereo (intensity coding above a band that moves from frame to frame) or
dual channel (two independent programmes), every bit rate that DAB allows, with its own masking model, the CRC of the
side information, the scale factor CRC of DAB and the programme associated data at the end of each frame. The analysis
window is the table of the standard. A frame leaves one frame late, because it carries the check
of the scale factors of the next one.

In the service: `source = mp2` with `dab_input`, `bitrate_kbps` and `mp2_sample_rate`; the multiplexer signals the
component as `dab`. Offline:

```sh
build/synwave-mp2enc --bitrate 160 --mode joint_stereo --channels 2 --in audio.raw --out programme.mp2
```

The frames of an external Layer II encoder can be checked (header and size) with `dab_mp2.hpp` and given to the multiplexer
as they are: their CRCs are not checked and PAD is not inserted into them.

At 24 kHz a frame lasts two logical frames of the multiplex and its first half belongs in an even one. The service waits for
it when it sends its own frames; nothing aligns the frames of an external encoder.

## Channel modes and input layouts

`channel_mode` of the service (`--mode` of the offline tools) is `auto` (mono or stereo as `stereo` says), `mono`, `stereo`
(the two sides apart), `joint_stereo`, `dual_mono` or `parametric_stereo`. DAB+ has no dual mono mode, Layer II has no
parametric stereo, and MPEG Surround is not implemented in any codec. A combination that cannot be coded is refused with its
reason. `docs/SUPPORT_MATRIX.md` lists every codec, mode, sample rate and bit rate, each decoded by a decoder that is not
ours (`tools/mode_check.py`). The tools take 1 to 8 input channels; the service takes more than two only with
`dab_input_downmix = on` (or `fm_input_downmix`), which mixes them down to stereo after ITU-R BS.775 and leaves the LFE
channel out.

## Headers once in a super frame

`sbr_header_once` (`--sbr-header-once on`), off unless asked for, writes the SBR header, and that of parametric stereo, in the first access unit of each super frame only. A receiver still starts at any super frame. It saves 16 bits (25 with parametric stereo) in each further access unit, which go to the audio.

## Beside ODR-AudioEnc

`tools/odr_bench.py` codes the same signals with SYNWAVE and with ODR-AudioEnc (FDK AAC for DAB+, its Layer II library for DAB), decodes both with the same decoders and reports the spectral distance, the error of left against right, processor time and peak memory, on x86-64 and ARM64. ODR-AudioEnc is built by the "AAC encoder" workflow as a test program; nothing of it is part of SYNWAVE. The workflow summary has the figures.

## What is still missing

- HE-AAC: tuning by listening (the optional tools included) and coding along time.
- HE-AAC v2: the finer quantisers and band grid, more than one set of parameters a frame.
- Layer II: tuning by listening.
- AAC LC: temporal noise shaping in short windows and tuning by listening.
- Live inputs (network, sound card, pipe) take 48 kHz only; the conversion of other rates is for files.

## Patents

AAC, HE-AAC and HE-AAC v2 may be covered by patents, and a licence may be needed to make, sell, distribute or use an encoder
or decoder, whatever the copyright licence of its source code. This project's GPL covers its code only: SYNWAVE grants no
patent licence. Before you distribute a build with the encoder, or a product that contains it, or put it into service, check
the situation where you are with the holders of the patents or their licensing programmes. A build without it:
`-DSYNWAVE_AAC_ENCODER=OFF`. This note is not legal advice.
