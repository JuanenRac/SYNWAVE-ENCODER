# Changelog

All notable changes to this project are documented here.

## [Unreleased]

### Added

- Multiband FM audio processor (`include/synwave/fm_processor.hpp`, documented in `docs/PROCESSOR.md`): 48 kHz stereo in, 192 kHz stereo with pre-emphasis out, fixed latency (4.5 ms with the default settings). Low cut, phase rotator, slow level control with a silence gate, five bands with compressor and look-ahead limiter, pre-emphasis, limiter of the pre-emphasis boost, clipper with a 15 kHz filter and overshoot correction, and a final limiter: no sample leaves above the configured ceiling. Simulated on a computer only; nothing has run on SYNWAVE hardware or been judged by listening.
- Minimal chain for a processor that runs short of time: the host reports its load, the chain changes with a crossfade, raises an alarm and returns after a configured stable time.
- Sound presets (neutral, voice, music, talk with music) and station settings in text files (`docs/examples/presets`, `docs/examples/processor.conf`); a damaged preset or one of another format is refused, and a preset changes on air with a crossfade.
- Meters of the processor (at most ten readings a second) and a way for a later multiplex power control to turn the output down.
- Host simulator of the processor (`tools/processor_sim.cpp`), on synthetic signals or raw files.
- Host tests for the processor: flatness of the band split, the filters, the ceiling under tones, sweeps, noise and bursts at 50 and 75 us, the level left around 19 kHz, silence, a thousand preset changes, the minimal chain and the latency.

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
