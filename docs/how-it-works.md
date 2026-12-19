# How juce-hotload works

juce-hotload plays a plugin while you work on it, and swaps in each new build without stopping the sound. This page
explains how, for anyone deciding whether to trust it, contribute to it or build on it. The source files named here
are in `src/` and `helper/`.

## The pieces

- **The app** (`juce-hotload`) owns the sound card, the MIDI input, the window and the controls. It never loads plugin
  code itself.
- **A helper** (`juce-hotload-helper`) loads exactly one plugin, VST3 or CLAP, and runs it. Each build of your plugin
  gets a new helper, and so does each effect in the chain. The app talks to a helper with one JSON object per line
  on its stdin and stdout (commands are listed at the top of `helper/main.cpp`), and passes audio through shared
  memory (`ipc.h`).

A plugin is treated as untrusted code. If it crashes, hangs or prints to stdout, only its helper is affected, and
the app reports it and keeps running.

## Finding your plugin

juce-hotload asks CMake, rather than searching folders. Given your project or a build folder, it writes a query
for the [CMake File API](https://cmake.org/cmake/help/latest/manual/cmake-file-api.7.html) into the build folder,
re-runs the configure step if needed, and reads CMake's answer: every target, every configuration and the exact
path of each VST3, CLAP, AU and Standalone it builds (`discovery`). A VST3's name and id come from the
`moduleinfo.json` JUCE writes into the bundle, so it doesn't have to be loaded to be identified.

## Noticing a build

The app polls the plugin's bundle on disk. A build counts as finished once its files have changed and then stayed
the same for 750 ms (`watch`). Waiting for quiet matters because JUCE writes several files, and a post-build step
rewrites `moduleinfo.json` after the link. Polling works the same on every platform and file system.

## Swapping in a new build

When a build is finished:

1. **It's copied** to a folder of the app's own, and the copy is loaded (`copies`). Your build folder is never
   locked (Windows) or cached by the system (macOS), so the next build can always overwrite it.
2. **A new helper loads the copy**, while the old build keeps playing.
3. **The old build's state** (its parameters and whatever the plugin saves with `getStateInformation`) is passed to
   the new one, so your settings carry over.
4. **Both play side by side** for a moment. The notes being held are played again on the new build, so a held chord
   carries on.
5. **The output crossfades** from old to new over 30 ms, and the old helper is stopped (`live`, `session`).

If the new build fails to load, it's reported and the old one keeps playing. If a build crashes while playing, you
hear silence until the next build, which starts from the state saved a few seconds before the crash. The state is
saved every 3 seconds for this.

The plugin's window moves to the new build too: the new helper opens its editor where the old one was.

## Playing in real time

The audio thread in the app never allocates memory, takes a lock or waits on a helper beyond the block's deadline.
For each block, it writes the input and the MIDI into shared memory, wakes the helper, and waits only until most of
the block's time has passed. A helper that's late costs that block as silence, never a glitch in the app or a hang.
The footer counts late blocks so you can see if your plugin is too slow.

Effects in the chain run the same way, each in its own helper, each block handed from one to the next within the
same deadline. Effects aren't reloaded when your plugin is: they keep their settings across builds. An effect that
crashes, or doesn't answer for 3 seconds, is bypassed.

## What it plays

- **An instrument** gets MIDI: a pattern from the library (420 files by instrument and genre, in
  `Music/juce-hotload/MIDI`), a MIDI file, a MIDI keyboard, or the on-screen pads.
- **An effect** gets a test signal (pulse, sine or noise), or an installed instrument played into it.

## What it remembers

For each project it keeps the plugin's last settings, the effect chain and each effect's settings, so the next
session starts where you left off (`memory`). `juce-hotload play --fresh` starts without them.
Everything stays on your computer: the controls talk to the app over a local connection that only accepts requests
carrying a per-session token.

## Tests

The tests use tiny CLAP plugins built with the project, and play them on a silent audio device, so they need no
third-party plugins and no sound card. The Python suites in `tests/` drive the real programs, including reloading a
plugin while it plays. CI runs them on macOS and Windows. See [CONTRIBUTING](../CONTRIBUTING.md).
