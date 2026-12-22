# Multiband FM audio processor

One processor per FM station: clean stereo audio in, processed audio with pre-emphasis out, ready for the stereo generator of SYNWAVE-MUX. DAB+ does not go through it.

**Honest status:** it runs on a computer with synthetic signals. It has not run on SYNWAVE hardware or on the compute module, its processor load there has not been measured, and nobody has judged its sound by listening. The presets are starting points.

## Chain

| Step | Block | Rate |
|---:|---|---|
| 1 | Input: non-finite values become silence and are counted, optional channel swap, low cut, input gain | 48 kHz |
| 2 | Phase rotator (all-pass), which makes speech more symmetrical | 48 kHz |
| 3 | Slow level control, frozen below the gate level | 48 kHz |
| 4 | Five bands, fourth-order Linkwitz-Riley crossovers with all-pass compensation, so the sum is flat | 48 kHz |
| 5 | Compressor and look-ahead limiter in each band, both channels linked | 48 kHz |
| 6 | Mix of the bands, drive | 48 kHz |
| 7 | Up-sampling by four, pre-emphasis of 50 or 75 us | 192 kHz |
| 8 | Limiter of the boost: only what pre-emphasis added is turned down | 192 kHz |
| 9 | Clipper, 15 kHz linear-phase filter, two passes of overshoot correction and a final look-ahead limiter | 192 kHz |
| 10 | Output gain, only downwards, for a later multiplex power control | 192 kHz |

No sample leaves above `ceiling` (1 is the deviation the station leaves for audio). The limit is on the 192 kHz samples, which is what the multiplexer receives. Multiplex power control (ITU-R BS.412) and any clipping of the multiplex are not part of this processor.

## Use

```cpp
#include "synwave/fm_processor.hpp"

synwave::encoder::ProcessorStation station;   // parse_station() reads docs/examples/processor.conf
synwave::encoder::ProcessorPreset preset;     // parse_preset() reads docs/examples/presets/*.preset
synwave::encoder::FmProcessor processor(station, preset);
processor.process(samples48k, count, out192k);  // interleaved left/right; 4 output frames per input frame
```

- `set_preset()` changes the sound on air with a crossfade. A preset that fails the checks is refused and the current one stays.
- `report_load()` is how the host says how much of the available time the processing used. At `cpu_high` the minimal chain takes over (steps 1, 7, 8 and 9, with the same latency) and an alarm is raised; the full chain returns after `cpu_recover_s` seconds at `cpu_low` or less. The library does not measure time itself.
- `take_meters()` gives the peaks, the level control gain, the reduction of each band and of the boost, the share of clipped samples, the load and the chain in use, at most ten times a second.
- `latency_ms()` is fixed by the station settings: 4.5 ms with the defaults.
- The object is not thread safe, and it allocates memory when the preset or the chain changes.

## Simulator

```bash
cmake -S . -B build && cmake --build build
./build/processor_sim --station docs/examples/processor.conf --preset docs/examples/presets/music.preset --signal sweep --seconds 10
./build/processor_sim --in audio_48k_stereo.f32 --out processed_192k_stereo.f32
```

## Checked by the host tests

The sum of the bands is flat within 0.5 dB from 30 Hz to 15 kHz; no sample passes the ceiling with tones, a sweep, noise and bursts, at 50 and 75 us; with noise driven into the clipper, what is left around 19 kHz is far below the audio; silence does not raise the level control; a thousand preset changes keep the ceiling; the minimal chain takes over and returns; the published latency matches the measured one.

## Not done or not known

- Load on the compute module, for one station and for several. The filters are not optimised (no NEON, no polyphase ceiling filter).
- Listening tests, and the tuning of the presets.
- Measurement with an independent demodulator of what reaches the pilot and the RDS carrier.
- The look-ahead limiters and filters work on samples: peaks between 192 kHz samples are not limited.
