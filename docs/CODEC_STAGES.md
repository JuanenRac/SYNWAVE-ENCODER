# DAB+ audio coding: what exists and what does not

DAB+ audio is HE-AAC v2 with a transform of 960 samples, carried in audio super frames (ETSI TS 102 563). SYNWAVE-ENCODER
**cannot code audio yet**. It has two things on the way there: an input for an external encoder and
the first stages of an encoder of its own.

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
access units out) with a test codec that is not audio. No real codec implements it, the service does not use it yet and
there is no loader of plug-ins.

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
| Quantiser with a scale factor | `aac_stages.hpp` | Error of dequantised values | No rate loop |

The test vectors are in the host tests (`tests/test_dabplus_superframe.cpp`, `tests/test_dab_pad.cpp`, `tests/test_mot.cpp`,
`tests/test_aac_stages.cpp`).

## Files of one sub-channel

`synwave-dabframes` makes and checks the files that SYNWAVE-MUX reads with `input.N = file:...`. It codes no audio: access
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

## An encoder of our own: what is missing

`include/synwave/aac_stages.hpp` and `include/synwave/aac_filterbank.hpp` are written from the standards, without code of
other encoders. **No sound can be coded yet.**

AAC LC, in the order it has to be written ("tables" means numbers printed in ISO/IEC 14496-3, subpart 4):

| # | Missing | Needs tables |
|---|---|---|
| 1 | Scale factor band offsets for 960 and 120 samples at the DAB+ core rates (48, 32, 24 and 16 kHz) | Yes |
| 2 | Huffman code books 1 to 11 for the spectrum, with the escape of book 11 | Yes |
| 3 | Huffman code book of the scale factor differences | Yes |
| 4 | Section data: choice of the code book of each band and its run lengths | No |
| 5 | `ics_info`, window groups and the interleaving of short blocks | No |
| 6 | Psychoacoustic model: masking thresholds, spreading, threshold in quiet, pre-echo control | No (own design) |
| 7 | Rate and distortion loop: scale factors and global gain that fit the bytes of each access unit, bit reservoir | No |
| 8 | Mid/side stereo decision and its mask | No |
| 9 | `individual_channel_stream`, `channel_pair_element`, PAD and fill elements together in an access unit of exact size | No |
| 10 | Temporal noise shaping (optional for a first version) | Yes (coefficient quantisation is by formula; band limits are tables) |
| 11 | Input: framing of 960 samples, resampling to the core rate, low-pass | No |
| 12 | Connection to the service (`source`) and to the codec interface | No |

HE-AAC (spectral band replication), needed for the usual DAB+ bit rates:

| # | Missing | Needs tables |
|---|---|---|
| 13 | Complex QMF analysis bank of 64 bands and the 2:1 down-sampler for the core | Yes (window) |
| 14 | Time and frequency grid, envelope and noise floor estimation, tonality, inverse filtering modes | No (own design) |
| 15 | SBR frequency band tables (computed from the header), delta coding of envelopes and noise | No |
| 16 | SBR Huffman code books | Yes |
| 17 | `sbr_header`, `sbr_data` in the extension payload of the fill element, explicit signalling in the DAB+ header | No |

HE-AAC v2 (parametric stereo):

| # | Missing | Needs tables |
|---|---|---|
| 18 | Hybrid filter bank, inter-channel intensity and coherence, mono down-mix | Yes (filters) |
| 19 | PS parameter coding and its extension in the SBR data | Yes (Huffman) |

The tables are not in this repository. They have to be taken from the text of the standard and checked (each Huffman book is a
complete prefix code, which catches most copying mistakes), never from the code of another encoder or decoder. A first AAC LC
version also needs a decoder to check it against: this project uses its own, written from the same text.

## Patents

HE-AAC and HE-AAC v2 (AAC, SBR and PS) may be covered by patents, and a licence may be needed to make, sell or use an
encoder or decoder, whatever the copyright licence of its source code. SYNWAVE grants no patent licence. Check the situation
where you are, with the holders of the patents or their licensing programmes, before you distribute or put into service an
encoder of this format, this one included.
