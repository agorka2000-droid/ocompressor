# The sound, compared with the original

The original is the VST2 plug-in OCompressor (Delphi, 32-bit, the build of September 2013).

## How it was measured

A small 32-bit VST2 host loaded the original, set its parameters and recorded its output for three
test signals: a sine at sixteen levels, a sine that jumps between -30 and -3 dB, and drums. The same
settings and signals went through this version, and the two were subtracted sample by sample. 253 of
these recordings (every 307th sample from half a second on) are in `tests/original`, and
`ocomp_sound_test` compares with them on every build.

## Result

The difference between the two, relative to the sound:

| What | Recordings | On average | At most |
|---|---|---|---|
| Curve: threshold, ratio, knee, range | 67 | -93 dB | -76 dB |
| Attack, release, both envelopes | 32 | -84 dB | -73 dB |
| Detector: RMS, peak, edgy, smooth | 4 | -82 dB | -81 dB |
| EQ, for the sound and the detector | 7 | -81 dB | -78 dB |
| Drive: 20 types, before and after | 40 | -84 dB | -70 dB |
| Crossover | 4 | -86 dB | -60 dB |
| Limiter | 3 | -91 dB | -91 dB |
| Width, gains, dry, detector tone | 11 | -85 dB | -75 dB |
| MIDI sidechain | 6 | -83 dB | -81 dB |
| One channel | 1 | -86 dB | -86 dB |
| 32 and 48 kHz | 4 | -83 dB | -82 dB |
| The 74 presets, with the drums | 74 | -83 dB | -22 dB |

Six presets differ by more than -60 dB:

- *Telefon Break* (-22 dB) and *Harder Deeper* (-45 dB) drive the "Spring" shaper so hard that it
  is chaotic. The original does not repeat itself either: with an input louder by one millionth it
  differs from its own output by -20 and -50 dB. They sound the same, the samples are not.
- *Breaking The Low* (-46 dB), *Low Pressure*, *Kick Overdrive* and *Fat Low Bass* (-56 dB and less)
  have EQ bands or a crossover near 40 Hz. The original kept its filter coefficients in single
  precision, which moves such filters slightly. With the same rounding built into this version, the
  difference of *Breaking The Low* fell from -41 to -57 dB in a longer test.

## What differs on purpose

- **High sample rates.** The original counted its detector windows and its lookahead in samples, so
  at 96 kHz they were half as long and the compressor reacted differently. Here they are twice as
  long from 88.2 kHz on, four times from 176.4 kHz on: the sound stays that of 44.1 and 48 kHz, and
  the latency is 120, 240 or 480 samples. With the windows left alone, the two agree there as well.
- **Moving a control** glides over 8 milliseconds, and switches cross-fade. The original jumped,
  with clicks.
- **Bypass** is delayed like the sound, so switching it does not shift the track.
- **Double precision**, as above.
- **The start.** The drive types with a memory began with a thump, because their memory was not
  empty; now it is. The "Smooth" filter begins open instead of fading in.
- **NaN or infinity in the input** is taken as silence and does not stay in the filters.
- **Clip** stops at the same level on both sides.
- **Labels.** The original's gain faders read ±30 dB and went to ±40; its "Exp" button switched the
  linear envelope on and the other way round. The texts are right now, the presets sound the same.
- **The Q of the two shelves** is gone: it did nothing.
- **EQ frequencies** go down to 20 Hz, not 30.

## What was kept

- **The detector hears left and right added up**, so a sound in the middle is 6 dB louder to it than
  on one side, and a mono track needs a threshold 6 dB lower than the same track in stereo.
- **Output gain** does not change the band under the crossover.
- **The dry share of the drive** in the "Before" position is the input before its gain.
- **Dry gain** ends at -40 dB, not at silence.
