# juce-hotload

A hot-reload host for JUCE plugin development: open your project once, then every build is picked up and played,
on macOS and Windows. The host itself works with any VST3 or CLAP plugin; finding your plugin from the project is
JUCE-aware.

juce-hotload is an independent community project, not affiliated with or endorsed by JUCE or Raw Material Software.

Built so far: **finding your plugin, noticing new builds** (milestone 1), and **the helper** that loads one build
(the first step of milestone 2). Live audio and reloading come next.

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

The helper can be tried by hand:

```
echo '{"cmd":"load","path":"path/to/My Plugin.vst3"}
{"cmd":"render","seconds":2,"notes":[{"at":0,"length":1,"key":60}],"out":"out.wav"}
{"cmd":"quit"}' | build/juce-hotload-helper
```

## Build and test

```
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

C++20, CMake 3.22+, Python 3 for the helper's tests. Dependencies, all MIT and fetched at configure:
[nlohmann/json](https://github.com/nlohmann/json), the [VST3 SDK](https://github.com/steinbergmedia/vst3sdk)'s
interfaces, and the [CLAP](https://github.com/free-audio/clap) headers. The tests include a tiny CLAP synth, so
they need no third-party plugin; `JUCE_HOTLOAD_TEST_VST3=path/to/X.vst3` adds a VST3 to them.

## Not yet

Live audio through shared memory, reloading on each build, the plugin's window, MIDI and patterns, Projucer
projects: see the design doc.

## Licence

MIT.
