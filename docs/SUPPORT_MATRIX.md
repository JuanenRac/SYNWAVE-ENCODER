# Support matrix

Every codec, channel mode, sample rate and bit rate of the two encoders. Each combination that works was coded from two tones
and decoded with a decoder that is not ours (libfaad2 for DAB+, FFmpeg for Layer II), which checks the signalling, the sample
rate and each tone on its side; the others are refused with the reason shown. The table is the result of
`tools/mode_check.py`, which runs in CI. It says what is coded and decodes, not how good it sounds.

- DAB+ (TS 102 563): at 48 kbit/s and below every super frame has SBR, so the AAC LC rows up to that rate are HE-AAC.
- Sample rates are those of the audio. Layer II at 24000 has frames of 48 ms.
- The service takes bit rates up to 192 kbit/s; the offline tool `synwave-mp2enc` goes to 384.
- Low bit rates that are accepted are not all worth using.
- MPEG Surround is not implemented in any codec. More than two input channels are only mixed down to stereo.

| codec | mode | sample rate | bit rates that work (kbit/s) | refused, with the reason of the tool |
|---|---|---|---|---|
| AAC LC | mono | 32000 | 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | - |
| AAC LC | mono | 48000 | 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | - |
| AAC LC | stereo | 32000 | 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | - |
| AAC LC | stereo | 48000 | 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | 8: the bit rate is too low for HE-AAC |
| AAC LC | joint_stereo | 32000 | 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | - |
| AAC LC | joint_stereo | 48000 | 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | 8: the bit rate is too low for HE-AAC |
| AAC LC | dual_mono | 32000 | none | all: DAB+ has no dual mono mode (ETSI TS 102 563); Layer II has one (synwave-mp2enc) |
| AAC LC | dual_mono | 48000 | none | all: DAB+ has no dual mono mode (ETSI TS 102 563); Layer II has one (synwave-mp2enc) |
| HE-AAC | mono | 32000 | 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | - |
| HE-AAC | mono | 48000 | 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | - |
| HE-AAC | stereo | 32000 | 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | - |
| HE-AAC | stereo | 48000 | 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | 8: the bit rate is too low for HE-AAC |
| HE-AAC | joint_stereo | 32000 | 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | - |
| HE-AAC | joint_stereo | 48000 | 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | 8: the bit rate is too low for HE-AAC |
| HE-AAC | dual_mono | 32000 | none | all: DAB+ has no dual mono mode (ETSI TS 102 563); Layer II has one (synwave-mp2enc) |
| HE-AAC | dual_mono | 48000 | none | all: DAB+ has no dual mono mode (ETSI TS 102 563); Layer II has one (synwave-mp2enc) |
| HE-AAC v2 | parametric_stereo | 32000 | 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | 8: the bit rate is too low for parametric stereo (16 kbit/s or more) |
| HE-AAC v2 | parametric_stereo | 48000 | 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192 | 8: the bit rate is too low for parametric stereo (16 kbit/s or more) |
| HE-AAC v2 | dual_mono | 32000 | none | all: DAB+ has no dual mono mode (ETSI TS 102 563); Layer II has one (synwave-mp2enc) |
| HE-AAC v2 | dual_mono | 48000 | none | all: DAB+ has no dual mono mode (ETSI TS 102 563); Layer II has one (synwave-mp2enc) |
| MP2 | mono | 48000 | 32, 48, 56, 64, 80, 96, 112, 128, 160, 192 | 224, 256, 320, 384: this bit rate is not for a single channel |
| MP2 | mono | 24000 | 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 | - |
| MP2 | stereo | 48000 | 64, 96, 112, 128, 160, 192, 224, 256, 320, 384 | 32, 48, 56, 80: this bit rate is for a single channel only |
| MP2 | stereo | 24000 | 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 | - |
| MP2 | joint_stereo | 48000 | 64, 96, 112, 128, 160, 192, 224, 256, 320, 384 | 32, 48, 56, 80: this bit rate is for a single channel only |
| MP2 | joint_stereo | 24000 | 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 | - |
| MP2 | dual_mono | 48000 | 64, 96, 112, 128, 160, 192, 224, 256, 320, 384 | 32, 48, 56, 80: this bit rate is for a single channel only |
| MP2 | dual_mono | 24000 | 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 | - |
| MP2 | parametric_stereo | 48000 | none | all: Layer II has no parametric stereo |
| MP2 | parametric_stereo | 24000 | none | all: Layer II has no parametric stereo |
