# juce-hotload

A hot-reload host for JUCE plugin development: open your project once, then every build is picked up and played,
on macOS and Windows. The host itself works with any VST3 or CLAP plugin; finding your plugin from the project is
JUCE-aware.

juce-hotload is an independent community project, not affiliated with or endorsed by JUCE or Raw Material Software.

Built so far: **finding your plugin, noticing new builds** (milestone 1), and milestone 2: **each build in its own
helper**, **played live**, **reloaded on every build**, with **the plugin's window** and **effects after it**.

## What it does now

- **Finds your plugin targets from CMake itself.** Point it at your project folder (or a build folder). It asks
  CMake for its code model through the [File API](https://cmake.org/cmake/help/latest/manual/cmake-file-api.7.html),
  so every VST3, CLAP, AU and Standalone output of every configuration is known by its real path, with no
  scanning and no picking files. Build folders up to two levels down (`build/`, `cmake-build-debug/`,
  `out/build/x64-Debug/`) are found when their source is your project.
- **Reads a VST3's identity without loading it**, from the `moduleinfo.json` JUCE writes into the bundle.
- **Notices finished builds.** `watch` reports a build once its files have changed and then stayed still (JUCE
  writes several files, and rewrites `moduleinfo.json` after the link).

- **Loads each build in its own process.** `juce-hotload-helper` loads one VST3 or CLAP, renders it offline, and
  saves and restores its state, driven by one JSON object per line on stdin/stdout. A new build gets a new helper:
  plugin code is never unloaded in place. Anything the plugin prints goes to stderr, never into the protocol.
- **Loads a copy, never the build itself,** so the build folder is never locked (Windows) or cached (macOS).
- **Reloads every build while it plays.** `play` follows your project: when a build lands it is copied, loaded
  in a fresh helper, given the plugin's state from the build playing now, and crossfaded in over 30 ms, with the
  notes being held played again on the new build. A build that fails to load is reported and the last one keeps
  playing. After a crash, the next build starts from the state saved a few seconds before it.
- **Plays it live.** `play` opens your sound card and runs the plugin in its helper, one block at a time through
  shared memory. The helper gets most of each block's time and no more: a late block plays as silence, and a
  crashed plugin is reported, while the app keeps running. An instrument plays a looping pattern (`chord`, `arp`,
  `bass`, `climb` across the whole range, `hit` on every beat, or for drum plugins `drums`, a two-bar groove on
  General MIDI drum notes, and `kit`, every GM drum note in turn), with tempo and position for plugins that sync
  to the host. An effect gets a test signal (`pulse` on every beat, `sine`, `noise`).
- **Has a library of drum grooves.** Two dozen of them, from sparse to dense, straight to swung, in 3, 4, 5 and 7,
  all on eight core GM drum notes (`juce-hotload grooves` lists them). Start on one with `--pattern broken`, then
  type while it plays, each followed by Enter: `]` next, `[` previous, `groove waltz`, `tempo 140` (kept for every
  groove; `tempo auto` to undo), `vary` (each repeat a little different, with fills; or start with `--vary`). The
  change lands on the next bar line.
- **Opens the plugin's window.** The plugin's own editor opens in a window when `play` starts (`--no-window` to
  skip). Each new build's window opens where the last one was, at its size if the editor can resize. Closing it
  does not stop playing; a rebuild opens it again, or type `w` and Enter. The helper runs a real message loop on
  its main thread (the NSApplication run loop, or a Win32 message loop), so the editor, and a JUCE plugin's Timers,
  work as they do in a DAW; audio stays on its own real-time thread.
- **Plays effects after it.** `--then path/to/Effect.vst3` (or `.clap`, repeatable) plays your plugin through
  installed effects, in order, each in a helper of its own, within the same per-block deadline (a late block is
  silence). Effects are loaded once and never reloaded, so their settings survive every build; their windows open
  too. An effect that fails to load is reported and skipped; one that crashes or stops answering is reported and
  bypassed, and your plugin plays on.
- **Remembers, per project,** where the plugin's window was and each effect's settings and window, matched by the
  effect's path and plugin ID, and restores them on the next run. They are kept in one JSON file per project in
  `~/Library/Application Support/juce-hotload/sessions/` (macOS) or `%APPDATA%\juce-hotload\sessions\` (Windows),
  never in your project; `JUCE_HOTLOAD_STATE_DIR` names another folder.

## Use

```
cmake -S . -B build && cmake --build build
juce-hotload targets path/to/your/project          # what is there
juce-hotload targets path/to/your/project --json   # the same, for other tools
juce-hotload watch path/to/your/project            # report each build as it lands
juce-hotload watch path/to/your/project --config Debug --json
```

The first time, the tool adds its query to the build folder and re-runs CMake's configure on it (with the
build folder's own cmake and cache) so CMake answers. `--no-configure` leaves that to you.

Play your plugin, then build as usual: each build is swapped in as it lands. It prints, each second, how many
blocks were on time, the slowest block as a share of its time, and the peak level:

```
juce-hotload play path/to/your/project                     # its VST3, most recent configuration
juce-hotload play path/to/your/project --plugin MySynth --format clap --config Debug --pattern arp
juce-hotload play path/to/your/drums --pattern broken --vary
juce-hotload play "path/to/My Effect.vst3" --input pulse   # one bundle, reloaded when it changes
juce-hotload play path/to/your/project --then "/Library/Audio/Plug-Ins/VST3/Some Reverb.vst3"
juce-hotload play path/to/your/project --then a.vst3 --then b.clap --no-window
```

The helper can be tried by hand:

```
echo '{"cmd":"load","path":"path/to/My Plugin.vst3"}
{"cmd":"render","seconds":2,"notes":[{"at":0,"length":1,"key":60}],"out":"out.wav"}
{"cmd":"quit"}' | build/juce-hotload-helper
```

Its commands are listed at the top of `helper/main.cpp` (`open_window`, `window_frame` and `close_window` among
them).

## Build and test

```
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

C++20, CMake 3.22+, Python 3 for the tests; macOS 14.4 or later, or Windows 10 or later. Dependencies, fetched at
configure: [nlohmann/json](https://github.com/nlohmann/json), the
[VST3 SDK](https://github.com/steinbergmedia/vst3sdk)'s interfaces and the [CLAP](https://github.com/free-audio/clap)
headers (all MIT), and [miniaudio](https://github.com/mackron/miniaudio) for the sound card (public domain or
MIT-0). The tests include a tiny CLAP synth and a tiny CLAP gain effect and play them on miniaudio's null device,
so they need no third-party plugin and no sound card (the window tests open real, empty windows); `JUCE_HOTLOAD_TEST_VST3=path/to/X.vst3` adds a VST3 to them.

## Not yet

MIDI from a keyboard, audio input for effects, `.mid` files as patterns, Projucer projects: see the design doc.

## Licence

MIT.
