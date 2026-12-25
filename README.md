<h1 align="center">OCompressor</h1>

<p align="center">
  <b>A free, open-source compressor with drive, EQ and a MIDI sidechain.</b><br>
  CLAP and VST3 for Windows and macOS, and an Audio Unit on macOS.
</p>

<p align="center"><img src="docs/images/ocompressor.png" width="1000" alt="OCompressor: input and threshold faders, the compression curve, the level before and after over time, gain reduction and output on top; the compressor's knobs, crossover, width and limiter in the middle; the EQ with its spectrum, the detector and the drive below"></p>

OCompressor was first a VST2 plug-in written in Delphi between 2007 and 2013. This is the same
compressor written anew in C++ for today's formats: the same sound and presets, a new interface, and
controls that move without clicks. How close the sound is, and what differs on purpose, is measured
in [docs/sound.md](docs/sound.md).

## Features

- **Compressor**: threshold, ratio from 1:1 to 1:∞, knee, attack, release, and a range
  over the threshold after which the level grows freely again. The gain moves exponentially or in a straight line, edgy or smooth.
- **Detector**: RMS in two windows, for lows and highs, or peak. It looks ahead by 120 samples, and
  can be made to hear the highs louder.
- **MIDI sidechain**: notes drive the compressor instead of the sound or together with it, with an
  attack and a release of their own. Pumping without a kick track.
- **Three-band EQ** with a spectrum, for the sound or only for what the detector hears.
- **Drive** before or after the compressor: 20 characters from *Valve* to *Hysteresis*, with tone
  and mix.
- **Crossover**: leave the lows alone and compress the rest.
- **Stereo width**, **dry gain** for parallel compression, and a **limiter** in three shapes.
- **74 presets** of the original, and its files (`.fxp`, `.fxb`) open. Presets are saved in the same
  format.
- The curve, the level before and after over time, gain reduction, and meters with maxima.
- Everything you hear can be automated. Mono and stereo, any sample rate.

The sidechain listens to the track itself or to MIDI; there is no input for another audio track.

## Using it

| | |
|---|---|
| Drag a knob, a fader or a number, or turn the wheel over it | change it (Shift: finer) |
| Double-click it | back to its default |
| Right-click it, or click its value | type a value |
| Drag a node of the EQ | frequency and gain |
| Wheel over node 2 | its Q |
| **In** and **Out** in the level picture | show or hide the level before and after |
| Click a maximum | start it again |
| Drop an `.fxp` file on the window | open it |

For the MIDI sidechain send notes to the plug-in and turn **Audio / MIDI** to the right. With **C1**
only the note 36 counts, so that a drum pattern can drive it with its kick.

The window can be resized; **View** sets the size of what is in it.

## Installing

Get the installer from the [releases](https://github.com/agorka2000-droid/ocompressor/releases/latest):
the `.exe` for Windows 10 and 11 (x64), the `.pkg` for macOS 10.15 or later (Apple Silicon and
Intel). They are not signed, so both systems warn about them; [docs/install.md](docs/install.md)
tells how to go on, and what goes where.

## Building

CMake 3.21+ with Visual Studio 2022 on Windows or Xcode's command-line tools on macOS; everything
else is fetched at configure time.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The plug-ins land in `build/plugins`. `packaging/windows` (Inno Setup) and `packaging/macos` turn
them into installers; `.github/workflows/release.yml` builds and tests both, and publishes them for
a `v*` tag.

## Tests

- `ocomp_sound_test` compares the compressor with 253 recordings of the original plug-in, checks the
  curve and the high sample rates, plays every preset, and reads damaged preset files.
- `ocomp_test_host` loads the built `.clap` like a DAW would: parameters and their texts, automation
  in blocks of any size, saved state, latency, notes, mono and stereo, 8 to 384 kHz, clicks, NaN in
  the input, memory taken on the audio thread. With `--editor` it works the editor with the mouse
  (Windows); with `--gui 10` it shows it.

## Inside

| File | What |
|---|---|
| `src/comp_dsp.*` | the compressor: detector, curve, envelope, EQ, drive, limiter |
| `src/params.*` | the parameters, numbered as in the original, and their texts |
| `src/factory_presets.*` | the presets |
| `src/preset_file.*` | the saved state, `.fxp` and `.fxb` |
| `src/comp_plugin.*` | the CLAP plug-in |
| `src/editor_ui.*` | the editor (Dear ImGui, the same on every platform) |
| `src/win32/`, `src/mac/` | its window: Direct3D 11, Metal |

VST3 and AU come from the same CLAP through
[clap-wrapper](https://github.com/free-audio/clap-wrapper). On Linux the plug-in builds without an
editor and is not tested.

clap-wrapper passes on only the last automation point of each audio block. In the VST3, a jump in an
envelope can therefore come up to one block late; the CLAP takes every point at its sample.

## License

MIT, see [LICENSE](LICENSE). The code it is built from is listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md); about the name, see [TRADEMARKS.md](TRADEMARKS.md).
The graphics of the original plug-in are not part of this repository.
