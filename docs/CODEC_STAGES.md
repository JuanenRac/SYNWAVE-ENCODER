# DAB+ audio coding: what exists and what does not

DAB+ audio is AAC, usually as HE-AAC v2, with a transform of 960 samples, carried in audio super frames (ETSI TS 102 563).
SYNWAVE-ENCODER has two ways to get coded audio: **an AAC LC encoder of its own** and an input for an external encoder.

## The encoder of its own

`include/synwave/aac_encoder.hpp` codes AAC LC: 48 or 32 kHz, mono or stereo, super frames of 8 to 192 kbit/s. It has long,
start, short and stop windows, mid/side stereo per band, a simple masking model and one loop for the six (or four) access
units of a super frame, so the bytes go where the audio needs them. PAD data goes in front of each access unit.

**AAC LC is the default** and wants higher bit rates than a usual DAB+ service: about 96 kbit/s or more for stereo. It
accepts lower rates and narrows the audio bandwidth.

**HE-AAC (spectral band replication) is there too, off unless asked for.** The core then codes the audio below a crossover
(6.4 to 8.25 kHz, by the bit rate) at 24 kHz, and `sbr_encoder.hpp` describes the band above it (up to 15.4 to 18.4 kHz):
one or four envelopes a frame, noise floors and inverse filtering, the two channels apart. It is meant for about 32 to
80 kbit/s. **There is no parametric stereo (HE-AAC v2)**, no channel coupling, no added sinusoid and no 32 kHz output.
A super frame whose description of the high band does not fit is sent without it.

In the service: `source = aac`, `bitrate_kbps`, `sbr` (`off` unless set) and `dab_input` (any input of the service, or `fm`).
The service takes 48 kHz.
To build without the encoder: `cmake -DSYNWAVE_AAC_ENCODER=OFF`. Offline, from raw 16 bit PCM:

```sh
build/synwave-aacenc --bitrate 128 --channels 2 --in audio.raw --out programme.dabp
build/synwave-aacenc --bitrate 64 --sbr on --channels 2 --in audio.raw --out programme.dabp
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
- `tools/sbr_check.py` codes generated signals with SBR and decodes them with libfaad2: below the crossover it compares the
  waveform, above it the energy in bands of 750 Hz, and the timing of both halves. **Not a listening test.** With broad
  signals the level above the crossover comes back within about 1 dB; with hits over steady tones the decoder gives it
  about 2.5 dB lower, and where the low band is little more than a few pure tones under a noisy high band, several dB lower (the
  limiter of the decoder, left as it is by default).
- `tools/chain_check.py` sends two tones through the service, the multiplexer of SYNWAVE-MUX and an ETI(NI) file into the
  dablin receiver, which must give the tones back and report no damaged data, with AAC LC and with HE-AAC, where a band of
  noise above the crossover must come back too. This is a software receiver, not a radio.
- The same workflow runs ten encoders at once on an ARM64 runner. That runner is not a Compute Module 5.

**Not checked:** no listening test, no comparison by ear with another encoder, no DAB+ receiver, no run on a Compute Module 5.
The masking model, the block switching thresholds and every choice of the SBR description are a first choice, not tuned by
listening. SBR has not been compared with another HE-AAC encoder.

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
| Layer II frame layer: header, frame sizes | `dab_mp2.hpp` | Known headers, every allowed combination | No audio, no CRC, no bit allocation; no receiver |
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

Classic DAB audio is MPEG audio Layer II. Its audio coding is not here: the bit allocation, scale factor and window tables
are those of ISO/IEC 11172-3 and 13818-3. The frames of an external Layer II encoder can be checked (header and size) and
given to the multiplexer as they are. Their CRCs are not checked, PAD is not inserted into them, and at 24 kHz nothing
aligns the two halves of a frame with the frame counter of the multiplex.

## What is still missing

HE-AAC (spectral band replication): tuning by listening, added sinusoids for tones that the copy of the low band misses,
channel coupling, a finer time grid for transients, coding along time and 32 kHz output.

HE-AAC v2 (parametric stereo):

| # | Missing | Needs tables |
|---|---|---|
| 1 | Hybrid filter bank, inter-channel intensity and coherence, mono down-mix | Yes (filters) |
| 2 | PS parameter coding and its extension in the SBR data | Yes (Huffman) |

Also open for AAC LC: temporal noise shaping, resampling of other input rates, and tuning by listening.

## Patents

AAC, HE-AAC and HE-AAC v2 may be covered by patents, and a licence may be needed to make, sell, distribute or use an encoder
or decoder, whatever the copyright licence of its source code. This project's GPL covers its code only: SYNWAVE grants no
patent licence. Before you distribute a build with the encoder, or a product that contains it, or put it into service, check
the situation where you are with the holders of the patents or their licensing programmes. A build without it:
`-DSYNWAVE_AAC_ENCODER=OFF`. This note is not legal advice.
