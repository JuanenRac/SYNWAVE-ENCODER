# DAB+ audio coding: what exists and what does not

DAB+ audio is HE-AAC v2 with a transform of 960 samples, carried in audio super frames (ETSI TS 102 563). SYNWAVE-ENCODER
**cannot code audio yet**. It has two things on the way there.

## An external encoder

`include/synwave/external_encoder.hpp` runs a program that you supply, as a process of its own, and reads the DAB+ audio
super frames that it writes to its standard output. Every super frame is checked (Fire code, header, access unit CRCs and
Reed-Solomon bytes) before it is accepted; damaged data is dropped, not repaired. It is off by default; see
`docs/examples/external_encoder.conf`. SYNWAVE includes, links and distributes no encoder: the licence and the patent terms
of the program you use are yours to check. No real encoder has been tried with this input, only a stand-in process in the
host test. An encoder that sends its output as EDI can instead reach the multiplex through the EDI input of SYNWAVE-MUX.

## An encoder of our own, by stages

`include/synwave/aac_stages.hpp` is written from the standards, without code of other encoders.

| Stage | State |
|---|---|
| Access units of silence, AAC LC syntax, 960 samples, any size | Done; read back only by the test of this repository |
| Transform (MDCT of 960 coefficients, sine window) and its inverse | Done, on its own |
| Quantiser with a scale factor | Done, on its own |
| Huffman coding of spectrum and scale factors, scale factor bands | Not started: needs the tables of ISO/IEC 14496-3 |
| Psychoacoustic model, bit allocation, block switching, noise shaping | Not started |
| Spectral band replication (SBR) and parametric stereo (PS) | Not started |

Nothing has been compared with another encoder, and no decoder or receiver outside this repository has read these access
units. Until the Huffman stage exists the result can only be silence.

## Patents

HE-AAC and HE-AAC v2 (AAC, SBR and PS) may be covered by patents, and a licence may be needed to make, sell or use an
encoder or decoder, whatever the copyright licence of its source code. SYNWAVE grants no patent licence. Check the situation
where you are, with the holders of the patents or their licensing programmes, before you distribute or put into service an
encoder of this format, this one included.
