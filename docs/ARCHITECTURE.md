# SYNWAVE-ENCODER architecture

The encoding engines of SYNWAVE, developed by the project.

It takes samples from SYNWAVE-MEDIA and hands frames to SYNWAVE-MUX. DAB+ audio can be coded by its own AAC LC encoder or by an external encoder, and a multiplex can also arrive already coded (ETI or EDI). A multiband audio processor for FM is written as a library and has only run on a computer.

Flow: SYNWAVE-MEDIA (samples) -> SYNWAVE-ENCODER (codec registry) -> SYNWAVE-MUX (frames).

## Scope of the first laboratory step

FM only, one carrier, no power amplifier. The work starts on the FM path (stereo audio prepared for the composite) and on a DAB+ data model at the same time. SYNWAVE-MUX makes the FM composite and the RDS data; this repository only codes and prepares audio and service signalling.

## Pluggable codec interface

`include/synwave/codec.hpp` defines how an audio codec is attached. SYNWAVE links and ships no codec of anyone else: the AAC LC and HE-AAC encoder of this repository is its own (`docs/CODEC_STAGES.md`, with the patent note). The interface also lets a user plug in a codec of their own choice, supplied separately.

- `CodecConfig`: PCM sample rate, channels (1 or 2), target bit rate (8 to 384 kbps) and samples per channel in one frame (960 is the DAB+ frame length). `validate()` checks the ranges.
- `PcmFrame`: one frame of interleaved floats between -1 and +1, exactly `frame_samples * channels` values.
- `AccessUnit`: the bytes a codec produced for one frame.
- `Codec` (abstract): `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. Methods that can fail return an empty string on success and the problem otherwise. The state is `Unconfigured`, `Ready` or `Failed`; a failed encode leaves the codec `Failed` and appends nothing, and only `reset()` brings it back.
- `NullTestCodec` (`null-test`): does not compress. Each access unit is the frame as 16-bit little-endian PCM. It exists only for host tests, reports `test_only()` and is refused by the catalog unless `allow_test_codecs` is on. Never use it to transmit.
- `CodecCatalog`: creates a configured codec by name from the factories registered in it. The name `none` (the default) creates nothing.
- `parse_codec_selection()`: reads the codec name, `allow_test_codecs` and the `CodecConfig` values from a configuration text; see `docs/examples/codec.conf`. All values are in the file, none in the code.

A plug-in implements `Codec`, registers a factory in the catalog and is chosen with `codec = <name>`. The AAC encoder of this repository is also offered as such a plug-in, tried with host tests; nothing of this has run on SYNWAVE hardware.

## Multiband FM audio processor

`include/synwave/fm_processor.hpp` turns clean stereo audio at 48 kHz into processed audio at 192 kHz with pre-emphasis, ready for the stereo generator of SYNWAVE-MUX: low cut, phase rotator, slow level control with a silence gate, five bands with compressor and look-ahead limiter, pre-emphasis, clipper with overshoot correction and a final limiter that lets no sample above the configured ceiling. The delay is fixed (4.5 ms with the default settings). DAB+ does not go through it. It has run on a computer only, nothing calls it yet on the equipment and nobody has judged its sound by listening; see `docs/PROCESSOR.md`. Each band can also have a slow level control of its own, off by default, and the band compressors and limiters can be switched off.

## DAB+ audio super frame

`include/synwave/dabplus_superframe.hpp` packs the access units of 120 ms of audio into the super frame of ETSI TS 102 563: the header (audio parameters, access unit positions and Fire code), each access unit with its CRC and the Reed-Solomon RS(120, 110) check bytes with virtual interleaving, 120 bytes for every 8 kbit/s of the sub-channel. The access units must add up to `au_payload_bytes()`, so a codec plug-in has to size them to it. `read_super_frame` checks and unpacks, and does not correct errors. The builder takes access units as they are, so programme associated data has to be in them already. With the AAC encoder of this repository it has been decoded by the dablin software receiver in CI; not tried with a radio receiver.

## Programme associated data: dynamic label and DL Plus

`include/synwave/dab_pad.hpp` sends a text with the audio: the dynamic label of ETSI EN 300 401 (clause 7.4) and the DL Plus tags command of ETSI TS 102 980.

- `Inserter::set_message` takes a label of up to 128 bytes (UTF-8, or the EBU Latin repertoire with one byte a character) and up to four DL Plus tags; `next_pad_field` returns the X-PAD and F-PAD bytes of the next audio frame or access unit and repeats the label until it changes. `clear_display` asks receivers to remove it.
- The label goes in segments of 16 bytes, each with its CRC, and the whole label before its DL Plus command; toggle and link bits follow the changes. Short X-PAD and variable size X-PAD, one data sub-field per field.
- `data_stream_element` wraps a PAD field as the first element of a DAB+ access unit (ETSI TS 102 563, clause 5.4). The codec plug-in has to leave room for it, and the PAD of an access unit belongs to the audio of the next one.
- Settings and label come from a text, see `docs/examples/pad.conf`.

Not done: more than one data sub-field per field and the signalling of the application in the FIC, which belongs to the multiplexer. The label has been read back in CI with the software receiver of SYNWAVE-TOOLS, not with a radio receiver.

## Audio inputs, EDI and programme data

`include/synwave/stream_input.hpp` gives the service its audio: a looped file, raw PCM over TCP, RTP with L16 or L24, AES67 described by an SDP file, a sound card (USB included) through ALSA, an Icecast style HTTP stream or a program of the user. A source with its own clock is resampled to that of the service, VU meters (peak, RMS, held peak, clipping) and silence are reported, and no decoder of compressed audio is included. The multiplexer is fed with EDI over TCP or UDP, with PFT and Reed-Solomon if wanted. The dynamic label can take turns between the title and station messages, and the slideshow comes from a watched folder. The details are in `docs/RUNNING.md`. It also takes a GStreamer pipeline (`gst:`), anything VLC plays (`vlc:`) and a JACK client (`jack:`), through the programs of those projects; none of them is contained or linked.

## Channel modes: support matrix

| Mode | AAC LC / HE-AAC (DAB+) | HE-AAC v2 (DAB+) | Layer II (DAB) |
|---|---|---|---|
| `mono` | yes | no | yes |
| `stereo` | yes | no | yes |
| `joint_stereo` | yes | no | yes |
| `dual_mono` | no | no | yes |
| `parametric_stereo` | no | yes | no |

`channel_mode` selects the mode (`auto` by default); a combination that cannot be coded is refused with its reason. DAB+ takes 48000 or 32000 samples per second, Layer II 48000 or 24000. Inputs of 3 to 8 channels can be mixed down to stereo (off by default). MPEG Surround is not implemented. `docs/SUPPORT_MATRIX.md` lists every bit rate, each decoded with a decoder that is not ours.

## External encoder and own encoder

An external encoder that runs as a program of its own, and an AAC LC encoder of our own (with HE-AAC as an option that is off by default), are described in `docs/CODEC_STAGES.md`.

## Service

`synwave-encoderd` (`include/synwave/service.hpp`) runs the DAB+ path (super frames with PAD, to a file or as EDI over TCP to the multiplexer) and the FM processor path continuously. See `docs/RUNNING.md`.

## Today

- Audio input: interleaved PCM (16-bit, 24-bit, 32-bit float; 1 to 8 channels) converted to floats, with the allowed sample rates taken from a configuration text.
- FM path: pre-emphasis of 50 us (default) or 75 us, or none, working at 96 kHz or more; audio at another rate has to be resampled first.
- DAB+: a data model of ensemble, services, components and dynamic label text, with validation and a text reader, the packing of already coded access units into audio super frames, and the dynamic label with DL Plus tags as programme associated data. Audio coding in AAC LC, HE-AAC and HE-AAC v2, and in MPEG Layer II for classic DAB.
- A multiband FM audio processor (48 kHz in, 192 kHz out), as a library tried on synthetic signals.
- An AAC LC encoder of its own codes audio for DAB+ (`source = aac` in the service, at 48 kHz). AAC LC is meant for about 96 kbit/s and up in stereo; HE-AAC (SBR, off by default, always used at 48 kbit/s and below) is for about 32 to 80 kbit/s and HE-AAC v2 (parametric stereo, off by default) for about 24 to 48 kbit/s; it was checked with software decoders, not by ear or with a receiver. AAC may need a patent licence (`docs/CODEC_STAGES.md`).
- A service runs both paths: DAB+ super frames with silent audio or from an external encoder chosen by the user, with dynamic label and slideshow, to a file or as EDI over TCP.
- `synwave-dabframes` packs a file of access units, taken as opaque bytes, into DAB+ super frames for SYNWAVE-MUX and checks them; there is also a frame layer for classic DAB audio (MPEG Layer II). Neither codes audio. It can also put the dynamic label and the MOT slideshow into those super frames (not tried with a receiver).

All settings come from configuration texts, see `docs/examples/`. Everything runs on a host with synthetic data; nothing has run on SYNWAVE hardware.
- Live inputs (ALSA and USB sound cards, AES67 and RTP) with clock drift compensation, levels and silence detection; EDI output over TCP and UDP; checked in CI with other programs over the loopback address, not with real equipment.
- AAC LC and HE-AAC use a second psychoacoustic model by default (`psy_model = improved`; `classic` keeps the first). It comes closer to the source than the first one and is still further from it than the reference encoders.

![Architecture](../images/architecture.svg)
