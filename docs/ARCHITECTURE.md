# SYNWAVE-ENCODER architecture

The encoding engines of SYNWAVE, developed by the project.

It takes samples from SYNWAVE-MEDIA and hands frames to SYNWAVE-MUX. Which codec comes first and its patent situation are still open.

Flow: SYNWAVE-MEDIA (samples) -> SYNWAVE-ENCODER (codec registry) -> SYNWAVE-MUX (frames).

## Today

A codec registry in C++ that reports that no codec is available yet, with tests. There is no encoder.

![Architecture](../images/architecture.svg)
