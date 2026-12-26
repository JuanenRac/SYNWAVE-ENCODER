# Changelog

All notable changes to this project are documented here.

## [Unreleased]

## [0.0.9] - Per band level control, processor switches, meters and packages

- Project manifest: maturity `functional` and evidence `simulator`, shown by the README files and the banner. Tried with automated tests and simulation, not on real hardware.
- FM processor: a slow level control for each of the five bands, `band_agc` in a preset, off unless asked for, with target, speeds, range and gate of its own.
- FM processor: switches `multiband_compressor` and `band_limiters` in a preset (both on unless asked otherwise); preset files without the new keys are read and sound as before.
- `synwave-encoderd`: the status file gives the meters of the FM processor as `fm.processor`.

### Added

- The package build gives one installable package for arm64 and one for amd64 (`tools/make_package.py`), and the package is rehearsed in Debian trixie on both.

## [0.0.8] - Backup source, test signals, stereo alarm and more inputs

- `synwave-encoderd`: backup source (`fm_input_backup`, `dab_input_backup`) that takes over when the input is missing or silent and gives it back; off unless one is named.
- `synwave-encoderd`: test signals as an input (`test:tone`, `test:sweep`, `test:noise`, `test:channels`).
- `synwave-encoderd`: stereo alarm (`stereo_alarm_after_s`, off unless set): one side silent or the two sides in opposite phase, in the status and levels files.
- README files and architecture page (eight languages) brought up to date with what is merged. CodeQL action of the shared workflow brought up to date.
- Package build (started by hand): the encoder part of the compute module as a package that, once signed and published with a release, Studio can install and take back.
- Audio inputs `gst:` (GStreamer pipeline or address), `vlc:` (anything VLC plays) and `jack:` (JACK client), through the programs of those projects; none is contained or linked.
- The Layer II encoder takes less processor time (vector filter bank, tables made once).
- A loaded computer: `command:` and `vlc:` inputs are now prefilled with 200 ms (`_prefill = off` for the behaviour before) and `tcp:` can be (`_prefill = on`), the pipe from a program holds some seconds of audio and `arecord` keeps half a second instead of 200 ms.
- `sbr_header_once = on` (`--sbr-header-once on`), off unless asked for: SBR and parametric stereo headers in the first access unit of a super frame only.
- CI compares quality, processor time and memory with ODR-AudioEnc on x86-64 and ARM64 (`tools/odr_bench.py`), tries the new inputs with their real programs (`tools/input_check.py`) and counts the gaps of a late program (`tools/load_check.py`).

## [0.0.7] - Faster encoding, better quality options and programme data

- Several data sub-fields in one X-PAD field: `subfields = 1` to `4` in `pad.conf` (1, the factory value, keeps the output as it was). Variable size X-PAD only.
- Pictures of the slideshow can be resized and recompressed to what a receiver takes (320 x 240 JPEG of at most 51200 bytes): `slide_fit = on` in the service, `--slides-fit` in `synwave-dabframes`, off unless asked for. Needs libjpeg and libpng at build time (`SYNWAVE_SLIDE_FIT`, on when both are found); a picture that already fits is sent as it is.
- AAC LC temporal noise shaping: `tns = on` (`--tns on`), long windows only, off unless asked for.
- HE-AAC tools, each off unless asked for: added sinusoids (`sbr_harmonics`), a time grid that follows an attack (`sbr_transients`) and channel coupling (`sbr_coupling`, stereo without parametric stereo).
- HE-AAC v2 phase parameters (IPD and OPD): `ps_phase = on` (`--ps-phase on`), off unless asked for. It uses twenty bands and the aligned down-mix.
- `tools/tools_check.py`, run in CI, decodes each of these tools with libfaad2 and checks what it is for. With every new setting at its factory value the coded audio does not change.
- `psy_model = tuned` (`--psy-model tuned`), off unless asked for: a further model for AAC LC, HE-AAC, HE-AAC v2 and Layer II at 48 kHz. Mean log spectral distance of `tools/compare_references.py`, default to tuned, dB: AAC LC 128 kbit/s 0.84 to 0.78, HE-AAC 64 1.35 to 1.16, HE-AAC 48 1.70 to 1.47, HE-AAC v2 48 6.26 to 2.78, v2 32 6.64 to 3.20, Layer II 192 1.01 to 0.70, Layer II 128 1.91 to 1.59. Figures, not a listening test. In HE-AAC v2 it mixes the two sides down bin by bin, so opposite phase no longer cancels, describes twenty bands from 40 kbit/s and adds 512 samples (10.7 ms at 48 kHz) of delay. The default output does not change.
- File inputs at other rates, 8000 to 192000 Hz, can be converted to 48 kHz: `dab_input_resample` and `fm_input_resample` (off by default), `_rate` for raw files, and `--input-rate` in `synwave-aacenc` and `synwave-mp2enc`.
- Performance: the DAB+ encoder takes a fraction of the processor time it took, with the same output, byte for byte, in the six configurations compared on x86-64 (from 4.4 to 55 times real time for HE-AAC at 48 kbit/s on a desktop core, from 3.5 to 20 for AAC LC at 128 kbit/s). The inner loops are vectorised (NEON on 64 bit ARM, SSE2 and, on x86-64 Linux with GCC, AVX2 picked at start), the noise search counts bits without writing them and keeps what it has measured, the transforms allocate nothing, and the fixed tables are worked out once for all encoders of a program.
- Build: the codec targets are compiled with `-O3`, also in a Release build, where `-O2` used to take its place.
- CI: the ARM64 job reports how many times faster than real time one encoder runs in each mode.
- CI: the CodeQL actions are updated to their current revision.

## [0.0.6] - HE-AAC v2, Layer II, channel modes and a better psychoacoustic model

- README (eight languages) and architecture page: what the repository does today and the current number of automated tests.
- CI: a push starts the workflow only on `main`, so a pull request is checked once.

### Added

- HE-AAC v2 (parametric stereo) in the AAC encoder (`include/synwave/ps_encoder.hpp`), off unless asked for: `ps = on` with `sbr = on` in the service, `--ps on` in `synwave-aacenc`. Ten bands of intensity difference and coherence, one set a frame, and an energy keeping down-mix; no phase parameters. The two code books are established and checked against a decoder used as a black box (`tools/derive_ps_tables.py`). Checked with software decoders only.
- MPEG Layer II encoder for classic DAB (`include/synwave/mp2_encoder.hpp`, ETSI TS 103 466): 48 and 24 kHz, one channel or stereo, every DAB bit rate, with the CRC of the side information, the scale factor CRC and the programme associated data; `source = mp2` in the service and the offline tool `synwave-mp2enc`. Checked with software decoders only.
- The AAC and Layer II encoders are measured beside FFmpeg and fdkaac in CI (`tools/compare_references.py`), and the chain check runs HE-AAC v2 and Layer II through the multiplexer into the dablin receiver.
- Channel modes, chosen with `channel_mode` in the service and `--mode` in the offline tools: `auto`, `mono`, `stereo`, `joint_stereo` (Layer II intensity stereo, AAC mid/side), `dual_mono` (Layer II only) and `parametric_stereo`. A combination that cannot be coded is refused with its reason; `docs/SUPPORT_MATRIX.md` lists every codec, mode, sample rate and bit rate, each decoded by a decoder that is not ours (`tools/mode_check.py`, run in CI). MPEG Surround is not implemented.
- Inputs of 3 to 8 channels mixed down to stereo (ITU-R BS.775), off unless `dab_input_downmix` or `fm_input_downmix` is `on`.
- `dab_sample_rate = 32000` for DAB+ audio, HE-AAC included.
- `http:` inputs follow redirections, at most five, to an address of the internet or to the configured host; one that points to another machine of the computer or of its network is refused.

### Changed

- A second psychoacoustic model for AAC LC and HE-AAC, the default (`psy_model = improved`; `classic` keeps the first): in the comparison of `tools/compare_references.py` the decoded audio is closer to the source than with the first one, and still further from it than with the reference encoders.
- The DAB+ audio of the encoder and of the service always has SBR at 48 kbit/s and below, also when `sbr` is off: these rates are no longer coded as plain AAC LC. Stereo at 8 kbit/s and 48 kHz, and parametric stereo under 16 kbit/s, are refused. `synwave-dabframes` follows the same rule and refuses `--sbr off` at these rates.
- At 24 kHz the service starts each Layer II frame in an even logical frame of the multiplex.

### Fixed

- Titles of a stream that are not UTF-8 are read as Windows 1252, so typographic quotes and dashes no longer become blanks; a title with `';` inside is no longer cut.

## [0.0.5] - Live inputs, programme data and level meters

- VU meters of each path: peak, RMS, held peak and clipping flag of left and right, in the status file, in a `levels_file` of their own written every 100 ms and as bars on the terminal (`--meter`).
- New audio inputs of the service: a sound card through ALSA (`alsa:DEVICE`, USB cards included) and AES67 or other L16 / L24 streams described by an SDP file (`sdp:NAME`), with the choice of a stereo pair and of the network port.
- Clock drift compensation of live inputs: a buffer at a set level and a resampler that follows the source clock by up to 500 ppm, with its figures in the status file.
- Peak and RMS levels and silence detection of each path, an optional end of the service on silence (exit code 3) and a gain per input.
- EDI output over TCP and UDP to up to four addresses, with PFT and Reed-Solomon protection, the single stream form (DSTI) and time stamps.
- Dynamic label in the complete EBU Latin repertoire, several labels in turn (`labels_file`), artist and title lines in `dls_file` and a clear command.
- Slideshow from a watched folder: new pictures first, unfinished files wait, a time between pictures, removal after sending, and category, title and links from a `.params` file.
- CI checks of the live inputs, EDI outputs and programme data with FFmpeg, ALSA, dablin and the receiver and EDI analyzer of SYNWAVE-TOOLS (`tools/live_check.py`).

- HE-AAC (spectral band replication) in the AAC encoder (`include/synwave/sbr_encoder.hpp`), off unless asked for: `sbr = on` in the service, `--sbr on` in `synwave-aacenc`, at 48 kHz. Own 64 band analysis bank, a core at 24 kHz, envelopes, noise floors and inverse filtering; no parametric stereo, coupling or added sinusoids. Checked with software decoders only. HE-AAC may need a patent licence: see `docs/CODEC_STAGES.md`.
- The two SBR Huffman code books are established and checked against a decoder used as a black box (`tools/derive_sbr_tables.py`), the output is decoded and measured with libfaad2 in CI (`tools/sbr_check.py`), and the chain check also runs HE-AAC at 64 kbit/s into the dablin receiver.
- CI check of the whole DAB+ path: audio through the AAC encoder, the multiplexer of SYNWAVE-MUX and an ETI file into the dablin receiver (`tools/chain_check.py`).
- AAC LC encoder of SYNWAVE's own for DAB+ (`include/synwave/aac_encoder.hpp`): 960 sample frames at 48 or 32 kHz, mono or stereo, block switching, mid/side stereo, a masking model and a rate loop over each audio super frame, with PAD data. No HE-AAC or parametric stereo yet, so it is meant for about 96 kbit/s and up in stereo. AAC may need a patent licence: see `docs/CODEC_STAGES.md`.
- `synwave-aacenc`: DAB+ super frames from raw PCM, offline.
- The Huffman code books are established and checked against a decoder used as a black box (`tools/derive_aac_tables.py`), and the output of the encoder is decoded and measured with FFmpeg in CI (`tools/codec_quality.py`), with ten encoders at once on ARM64.
- Audio inputs of the service (`include/synwave/stream_input.hpp`): a looped file (WAV or raw), raw PCM over TCP, RTP with L16 or L24, an Icecast style HTTP stream through a decoder program of the user, or any program of the user that writes PCM. No decoder is included.
- The external DAB+ encoder can be given the audio of an input on its standard input (`dab_input`, Linux only).
- The dynamic label follows the title of a stream or a text file (`dls_file`), with DL Plus artist and title tags, and can be written to a file for another program (`label_out_file`).

### Changed

- Codec page: the two ways of connecting an external DAB+ encoder (super frames on standard output to `synwave-encoderd`, EDI to the multiplexer), the licences to check, and what the codec interface does not do yet. No audio codec is included.
- README (eight languages) and architecture page: what software receivers have read back, the EBU Latin label and the encoder as a plug-in.

## [0.0.4] - DAB+ super frames and programme data

- README (eight languages) and architecture page: the label and slideshow of `synwave-dabframes`, and the number of automated tests.
- `synwave-dabframes` puts the programme associated data in the DAB+ super frames: the dynamic label from a settings file or from the metadata of what is playing (lines of artist and title, the `StreamTitle` of a stream or one line `Artist - Title`, with DL Plus tags), and the MOT slideshow from a folder of JPEG and PNG pictures. A new `silence` command makes super frames of silent audio with it, `pack` adds it to coded access units that leave room, and `test-units --room` makes test units that do (`include/synwave/pad_source.hpp`, example in `docs/examples/now_playing.txt`). Not tried with a receiver.
- README (eight languages): `synwave-dabframes` under what is here today and the number of automated tests.
- The Layer II frame size is now multiplied in the width of the result.
- `synwave-dabframes` (`tools/synwave_dabframes.cpp`, `include/synwave/dab_test_units.hpp`): DAB+ super frames from a file of access units taken as opaque bytes, a check that gives the same access units back, and test access units that say in their own bytes that they are not audio. The file is what SYNWAVE-MUX reads as a sub-channel input.
- Frame layer of classic DAB audio (MPEG audio Layer II, `include/synwave/dab_mp2.hpp`, ETSI EN 300 401): the header as DAB allows it at 48 and 24 kHz, frame sizes, a check of a stream of frames and test frames that are not audio. No Layer II audio is coded or decoded.
- The project manifest and the texts of the README files (eight languages) describe what the repository does today in place of calling it a skeleton.
- AAC filter bank for DAB+ (`include/synwave/aac_filterbank.hpp`): fast MDCT of 960 and 120 coefficients, sine and Kaiser-Bessel derived windows, the four window sequences, overlap-add synthesis and a block switching decision with one frame of look-ahead. The transform of `aac_stages.hpp` now uses it. It still cannot code audio.
- Known-answer test vectors for the Fire code, the Reed-Solomon bytes, a whole silent super frame, a PAD field and a MOT header data group.
- `docs/CODEC_STAGES.md`: what is here, how each part is checked, and the list of what the AAC encoder still lacks.
- README (eight languages): the quick facts give the number of automated tests. The list of repositories includes SYNWAVE-IOS.

## [0.0.3] - Encoder service, audio processor and slideshow

### Added

- Encoder service `synwave-encoderd` (`tools/synwave_encoderd.cpp`, `include/synwave/service.hpp`, guide in `docs/RUNNING.md`): settings file, one frame every 24 ms, DAB+ super frames with silent audio or from an external encoder, to a file and to the multiplexer, the FM processor path from a file or TCP to a file, a state file and clean stop. Simulation only; there is no audio codec and nothing is transmitted.
- MOT slideshow in the X-PAD (`include/synwave/mot.hpp`, ETSI EN 301 234, EN 300 401 and TS 101 499), sharing the programme associated data with the dynamic label; transport identifiers are remembered across restarts. Not tried with a receiver.
- EDI over TCP to the multiplexer (`include/synwave/contribution.hpp`) with a connection that never blocks and is retried.
- Host tests for the slideshow, read back as a receiver would, and for the service.
- Input from an external DAB+ encoder (`include/synwave/external_encoder.hpp`, example in `docs/examples/external_encoder.conf`): a program of the user is run as a separate process, off by default, and the audio super frames it writes are found in the stream and checked. No encoder is included; no real one has been tried. Host tests in `tests/test_external_encoder.cpp`.
- First stages of an AAC encoder of our own for DAB+ (`include/synwave/aac_stages.hpp`, state and patent notice in `docs/CODEC_STAGES.md`): access units that carry silence, the 960 coefficient transform and the quantiser. It cannot code audio yet: Huffman coding, psychoacoustics, SBR and parametric stereo are not written. Host tests in `tests/test_aac_stages.cpp`.
- Host tests for the processor: flatness of the band split, the filters, the ceiling under tones, sweeps, noise and bursts at 50 and 75 us, the level left around 19 kHz, silence, a thousand preset changes, the minimal chain and the latency.
- Host simulator of the processor (`tools/processor_sim.cpp`), on synthetic signals or raw files.
- Meters of the processor (at most ten readings a second) and a way for a later multiplex power control to turn the output down.
- Sound presets (neutral, voice, music, talk with music) and station settings in text files (`docs/examples/presets`, `docs/examples/processor.conf`); a damaged preset or one of another format is refused, and a preset changes on air with a crossfade.
- Minimal chain for a processor that runs short of time: the host reports its load, the chain changes with a crossfade, raises an alarm and returns after a configured stable time.
- Multiband FM audio processor (`include/synwave/fm_processor.hpp`, documented in `docs/PROCESSOR.md`): 48 kHz stereo in, 192 kHz stereo with pre-emphasis out, fixed latency (4.5 ms with the default settings). Low cut, phase rotator, slow level control with a silence gate, five bands with compressor and look-ahead limiter, pre-emphasis, limiter of the pre-emphasis boost, clipper with a 15 kHz filter and overshoot correction, and a final limiter: no sample leaves above the configured ceiling. Simulated on a computer only; nothing has run on SYNWAVE hardware or been judged by listening.
- DAB+ audio super frame (`include/synwave/dabplus_superframe.hpp`, ETSI TS 102 563): header with its Fire code, access units with their CRC and the Reed-Solomon RS(120, 110) code with virtual interleaving, for 8 to 192 kbit/s, and a reader that checks a super frame without correcting it. It packs access units that a codec plug-in already produced; no audio codec is included and no audio is coded. Host tests in `tests/test_dabplus_superframe.cpp`.
- Dynamic label and DL Plus in the programme associated data (`include/synwave/dab_pad.hpp`, ETSI EN 300 401 and TS 102 980, example in `docs/examples/pad.conf`): labels of up to 128 bytes in segments with CRC, up to four DL Plus tags, clear display, short and variable size X-PAD with its F-PAD, and the data stream element that carries it in a DAB+ access unit (TS 102 563). Host tests in `tests/test_dab_pad.cpp`. Not tried with a receiver.

### Changed

- README (eight languages) brought up to date from the shared sources: what is here today and the features row of the status table now say what is in the repository.
- README (eight languages) and architecture page brought up to date from the shared sources: the multiband FM processor, the DAB+ audio super frame and the dynamic label with DL Plus.

## [0.0.2] - First release

### Added

- Audio input interface (`include/synwave/audio_input.hpp`): interleaved little-endian PCM, mono or stereo, 16-bit, 24-bit or 32-bit float, converted to floats between -1 and +1, with checks for partial frames, channel counts and non-finite values.
- FM pre-emphasis (`include/synwave/preemphasis.hpp`): 50 us or 75 us, or off, as a first-order filter with pre-warped corner frequencies; it refuses sample rates below 96 kHz.
- Front-end configuration text (`include/synwave/encoder_config.hpp`, example in `docs/examples/encoder.conf`): input format and rate, allowed sample rates, the rate of the FM path, pre-emphasis (default 50 us) and which paths are on (FM on, DAB+ off by default).
- DAB+ data model (`include/synwave/dab_model.hpp`, example in `docs/examples/ensemble.conf`): ensemble, services, audio components and dynamic label text, with validation of identifiers, labels and short labels, bit rates, protection profiles and the 864 capacity units of the ensemble, and a reader for a sectioned text. No DAB+ coding yet.
- Pluggable codec interface (`include/synwave/codec.hpp`, documented in `docs/ARCHITECTURE.md`, example in `docs/examples/codec.conf`): configuration, PCM input frame, access-unit output and state, a catalog that creates codecs by name, and a codec that does not compress (`null-test`) for host tests only, refused unless `allow_test_codecs` is on. No real audio codec is included or linked.
- Host tests for the codec interface (`tests/test_codec.cpp`): states, round trip, wrong frames, range checks, configuration text and catalog.
- Host tests for the limits and failure cases of the codec interface (`tests/test_codec_limits.cpp`): exact range limits, the sample encoding at its edges, refused samples that leave the output untouched, state handling after a failure, settings text edge cases (line ends, repeated keys, all-or-nothing on error, exact messages) and the catalog with a plug-in that is not the test codec. No audio is coded.
- Host tests for the limits and failure cases of the front end (`tests/test_front_end_limits.cpp`): the sample conversion at its edges and on refusal (nothing left behind), the channel split, pre-emphasis with settings that are not usable, its reset and stability, exact limits and messages of the configuration text, all-or-nothing on error and the shared text helpers.
- Host tests for the limits and failure cases of the DAB+ data model (`tests/test_dab_limits.cpp`): exact label, identifier, bit-rate and capacity limits, the order and wording of the checks, and the sectioned text (numbers, sections, line numbers, all-or-nothing on error).
- Host tests for all of the above, including the digital pre-emphasis response against the analogue one.
- The multiplexing of the FM composite and the RDS data belongs to SYNWAVE-MUX; this repository prepares audio and service signalling only.

### Fixed

- The pre-emphasis filter now refuses a time constant, a pole or a sample rate that is not a finite number (before, a NaN time constant or an infinite value built a filter that returned NaN or silence).

### Changed

- README (eight languages) and architecture page regenerated from the shared sources: new sections on the codec interface, the EDI input and the host twin.
- README in eight languages: what the repository holds today (audio input with pre-emphasis and the DAB+ data model) and its features marked as started.
- The name and e-mail of the author are now in the file headers and in an author section of the README in the eight languages.
- README (eight languages): SYNWAVE-UPDATER added to the related repositories.
- The workflows use the newer pinned versions of the actions they call.

## [0.0.1]

- Repository skeleton: Codec registry, empty until a codec exists; tests.
