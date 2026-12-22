# SYNWAVE-ENCODER architecture

The encoding engines of SYNWAVE, developed by the project.

It takes samples from SYNWAVE-MEDIA and hands frames to SYNWAVE-MUX. The equipment includes no DAB+ codec: a DAB multiplex arrives already coded (ETI or EDI) and each user can add a DAB+ encoder. The first version is to have a full multiband audio processor for FM, not written yet.

Flow: SYNWAVE-MEDIA (samples) -> SYNWAVE-ENCODER (codec registry) -> SYNWAVE-MUX (frames).

## Scope of the first laboratory step

FM only, one carrier, no power amplifier. The work starts on the FM path (stereo audio prepared for the composite) and on a DAB+ data model at the same time. SYNWAVE-MUX makes the FM composite and the RDS data; this repository only codes and prepares audio and service signalling.

## Pluggable codec interface

`include/synwave/codec.hpp` defines how an audio codec is attached. SYNWAVE does not ship, link or distribute any real audio codec: DAB+ audio needs HE-AAC, and every open encoder for it carries licence or patent conditions that are not compatible with the GPL of this project. The interface lets the DAB+ frame assembly (SYNWAVE-MUX builds the FIC, the MSC and the ensemble) be written and tested without one, and lets a user plug in a codec of their own choice, supplied separately and never added to this repository.

- `CodecConfig`: PCM sample rate, channels (1 or 2), target bit rate (8 to 384 kbps) and samples per channel in one frame (960 is the DAB+ frame length). `validate()` checks the ranges.
- `PcmFrame`: one frame of interleaved floats between -1 and +1, exactly `frame_samples * channels` values.
- `AccessUnit`: the bytes a codec produced for one frame.
- `Codec` (abstract): `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. Methods that can fail return an empty string on success and the problem otherwise. The state is `Unconfigured`, `Ready` or `Failed`; a failed encode leaves the codec `Failed` and appends nothing, and only `reset()` brings it back.
- `NullTestCodec` (`null-test`): does not compress. Each access unit is the frame as 16-bit little-endian PCM. It exists only for host tests, reports `test_only()` and is refused by the catalog unless `allow_test_codecs` is on. Never use it to transmit.
- `CodecCatalog`: creates a configured codec by name from the factories registered in it. The name `none` (the default) creates nothing.
- `parse_codec_selection()`: reads the codec name, `allow_test_codecs` and the `CodecConfig` values from a configuration text; see `docs/examples/codec.conf`. All values are in the file, none in the code.

A plug-in implements `Codec`, registers a factory in the catalog and is chosen with `codec = <name>`. Nothing of this has run with a real codec or on SYNWAVE hardware.

## DAB+ audio super frame

`include/synwave/dabplus_superframe.hpp` packs the access units of 120 ms of audio into the super frame of ETSI TS 102 563: the header (audio parameters, access unit positions and Fire code), each access unit with its CRC and the Reed-Solomon RS(120, 110) check bytes with virtual interleaving, 120 bytes for every 8 kbit/s of the sub-channel. The access units must add up to `au_payload_bytes()`, so a codec plug-in has to size them to it. `read_super_frame` checks and unpacks, and does not correct errors. No programme associated data is inserted yet. It has not been tried with a real codec or receiver.

## Today

- Audio input: interleaved PCM (16-bit, 24-bit, 32-bit float; mono or stereo) converted to floats, with the allowed sample rates taken from a configuration text.
- FM path: pre-emphasis of 50 us (default) or 75 us, or none, working at 96 kHz or more; audio at another rate has to be resampled first.
- DAB+: a data model of ensemble, services, components and dynamic label text, with validation and a text reader, and the packing of already coded access units into audio super frames. No DAB+ audio coding.
- A codec registry in C++ that reports that no codec is available yet, and the pluggable codec interface described above. There is no real audio codec.

All settings come from configuration texts, see `docs/examples/`. Everything runs on a host with synthetic data; nothing has run on SYNWAVE hardware.

![Architecture](../images/architecture.svg)
