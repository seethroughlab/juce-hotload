# Changelog

## Unreleased

- **The Windows download is built by GitHub Actions** from the release's tag (`release-windows.yml`), ready to have
  its programs signed through SignPath Foundation once the project is accepted (`CODE_SIGNING_POLICY.md`).
- **The Windows programs carry their name and version**, shown in their Properties.

## 0.2.0 (2026-12-20)

- **Projucer projects.** Open the folder with your `.jucer` file (or the file itself), and build in Xcode or
  Visual Studio as usual: juce-hotload works out where each configuration's plugin is built, by the Projucer's own
  rules, and reloads it on every build.
- **Live input for effects.** An effect can hear your microphone or an instrument plugged into the sound card,
  as well as the test signals. Choose it on the first card of the chain, or type `input live`; the sound card's
  input is opened only while it is chosen, and macOS asks for permission the first time. The test signals can now
  be switched while it plays too.
- **Audio Units (macOS).** Play your plugin's AU build with `--format au`, or open a project that builds only an
  AU. Each build is loaded straight from the build folder, never installed, and reloaded like the VST3: settings
  carried over, its own editor in the plugin window.
- **Linux**: the app, the helper and the tests build and run on Linux (x86_64 and ARM64). Sound through ALSA (so
  PulseAudio and PipeWire too), MIDI devices through the ALSA sequencer, plugin windows on X11, with the run loop
  VST3 and CLAP editors need there (JUCE's included). The controls are the page in your browser, as on Windows.
  `tools/package_linux.sh` makes a download; CI builds and tests on Ubuntu.
- **Builds with CMake 3.22** as the README says (it needed 3.24).
- A plugin rebuilt with the same size is noticed on every system (on Linux, file times are below zero).

## 0.1.1 (2026-12-19)

- **Plugins with more than one output or input bus no longer crash** (Sonic Charge Microtonic, for one, with its
  separate drum outputs). Every bus now gets its buffers in each block, as in a DAW; only the main ones are heard.
- **An example plugin to try it with**: `examples/demo-synth`, a small JUCE synth whose settings worth changing are
  in one file.

## 0.1.0 (2026-12-19)

The first public release.

- **Plays your plugin and reloads it on every build**, each build in a helper process of its own, so a crash
  leaves the app running. The plugin's state carries over from build to build. VST3 and CLAP, from CMake projects.
- **A native window on macOS**: a start page, a transport bar, a browser of patterns and of your plugins, the
  notes going in, and the chain from what feeds your plugin through its effects to the output.
- **420 MIDI patterns** by instrument (Drums, Bass, Chords, Arps, Leads, Pads) and genre, plus two dozen drum
  grooves; drop your own `.mid` files in.
- **Effects after your plugin**, chosen from a browser of your installed plugins by category, each in a helper of
  its own, remembered between sessions. Bundles holding several plugins (Serum 2 FX, Reaktor 6 FX) list each.
- **Plays a MIDI keyboard into your plugin**, and **saves the last 5 minutes** of what you heard.
- **Everything is also a typed command**, for the terminal and for other tools (`--json`).
