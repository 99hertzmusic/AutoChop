# AutoChop

Drop a vocal into AutoChop, or RECORD 1, 2 or 4 bars from a vocal track through the side chain. It slices it by word, syllable or phrase and plays a chop pattern in time with your track: 16 styles, MOVE (stutter pan + volume), FADE (soft edges), hand edits per slice and chop, UNDO / REDO.

Test vocals in `Test/vocals/` are our own, made with VocalMaker (Kokoro TTS, Apache-2.0 voices, sung with the WORLD vocoder).

Product page: https://99hertz.com/autochop

AutoChop is an instrument plugin (VST3 and AU on macOS, VST3 on Windows) built with [JUCE](https://juce.com) 8. AU: `aumu ACop Hz99` (1.2 was briefly an audio effect, `aufx ACfx`).

1.5: slice picks spread over the whole vocal (a different main slice per CHOP / SLICES, new slices in bars 3-4 and 7-8, RANDOM can reach any slice; older sessions keep their pattern and RANDOM), and a bigger, resizable window (80-160 %). `AutoChopTest variety <dir>` measures slice variety.

1.7: TRACK KEY. AutoChop finds the vocal's key when it loads (a key in the file name wins) and pitches the whole vocal into your track's key by the smallest move (-6..+5 semitones, relative keys need none), keeping its length, timing and formants. `AutoChopKeyTest <outdir> [labelled-vocal-dir] [n]` tests it.

Copyright (c) 2026 99 Hertz Limited

## Licence

AutoChop is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General Public License version 3 (AGPLv3). See [LICENSE](LICENSE).

Third-party parts:

- **JUCE** 8.0.13, used under its AGPLv3 open-source licence. Not included in this repo; CMake downloads it at build time.
- **TweetNaCl** (`Source/Licence/tweetnacl.c`, `tweetnacl.h`), public domain.
- **Barlow Condensed** and **Share Tech Mono** fonts (`Resources/Fonts/`), SIL Open Font License 1.1. The licence texts are included next to the fonts (`OFL-*.txt`).

Test vocals in `Test/vocals/` are our own, made with VocalMaker (Kokoro TTS, Apache-2.0 voices, sung with the WORLD vocoder).

## Building

You need CMake 3.22 or newer. JUCE 8.0.13 is fetched automatically on the first configure (or put a JUCE checkout at `./JUCE` to use that instead).

### macOS (Xcode command line tools)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DAUTOCHOP_COPY_PLUGIN_AFTER_BUILD=OFF
cmake --build build --config Release --target AutoChop_VST3 AutoChop_AU
```

The plugins end up in `build/AutoChop_artefacts/Release/`.

### Windows (Visual Studio 2022)

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DAUTOCHOP_COPY_PLUGIN_AFTER_BUILD=OFF
cmake --build build --config Release --target AutoChop_VST3
```

Copy `build\AutoChop_artefacts\Release\VST3\AutoChop.vst3` to `C:\Program Files\Common Files\VST3\`.

The GitHub Actions workflow in `.github/workflows/windows.yml` builds the same VST3 and wraps it in an NSIS installer (`scripts/installer.nsi`).
