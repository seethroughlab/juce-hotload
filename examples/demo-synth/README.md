# Demo Synth

A tiny JUCE synth to try juce-hotload with: one oscillator, a low-pass filter with a cutoff knob, and a window that
draws the wave it plays.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
juce-hotload play .
```

(JUCE is downloaded at configure; `-DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE` uses a copy you already have.)

While it plays, open `src/Sound.h`, change `kWave` to `Wave::saw` or `kColour` to `0xfff97316`, and build again. A
moment later you hear the new build, with the notes still playing and the cutoff where you left it.

## The demo video

juce-hotload's demo video was made from this example: a 50 second screen recording of juce-hotload's
window only (`screencapture -v -R`), with those two edits and builds, then a pattern from the library, typed as
`load Arps/Synthwave/Up 16ths in A minor, i-bVI-bIII-bVII`. The sound is juce-hotload's own: `save 1` writes the
last minute of what it played, lined up with the picture at the moment the wave changes.
