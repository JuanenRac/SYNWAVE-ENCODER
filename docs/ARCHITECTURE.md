# SYNWAVE-ENCODER architecture

The encoding engines of SYNWAVE, developed by the project.

It takes samples from SYNWAVE-MEDIA and hands frames to SYNWAVE-MUX. Which codec comes first and its patent situation are still open.

Flow: SYNWAVE-MEDIA (samples) -> SYNWAVE-ENCODER (codec registry) -> SYNWAVE-MUX (frames).

## Scope of the first laboratory step

FM only, one carrier, no power amplifier. The work starts on the FM path (stereo audio prepared for the composite) and on a DAB+ data model at the same time. SYNWAVE-MUX makes the FM composite and the RDS data; this repository only codes and prepares audio and service signalling.

## Today

- Audio input: interleaved PCM (16-bit, 24-bit, 32-bit float; mono or stereo) converted to floats, with the allowed sample rates taken from a configuration text.
- FM path: pre-emphasis of 50 us (default) or 75 us, or none, working at 96 kHz or more; audio at another rate has to be resampled first.
- DAB+: a data model of ensemble, services, components and dynamic label text, with validation and a text reader. No DAB+ coding.
- A codec registry in C++ that reports that no codec is available yet. There is no encoder.

All settings come from configuration texts, see `docs/examples/`. Everything runs on a host with synthetic data; nothing has run on SYNWAVE hardware.

![Architecture](../images/architecture.svg)
