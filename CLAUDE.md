# juce-hotload

A hot-reload host for JUCE plugin development (macOS and Windows; VST3 and CLAP): point it at a CMake project once,
and every finished build is copied, loaded in a fresh helper process, given the state of the build playing now, and
crossfaded in while it plays. Not affiliated with JUCE. MIT. Keep it small: a host for hearing a plugin while you
change it, not a DAW.

## Where things are
- `src/`: the app. `discovery` (plugin targets from the CMake File API), `jucer` (or from a Projucer project's
  `.jucer` file and exporters), `watch` (a build is ready once its files
  stop changing), `copies` (load a copy, never the build), `helper_process` (one JSON object per line to a helper),
  `ipc` + `live` (the sound card in the app; each block handed to a helper through shared memory, with a deadline),
  `session` (the build playing now, the switch to the next, the effects after it, the windows), `panel` +
  `panel_page.cpp` (the controls page), `pattern`, `grooves`, `groove_control`, `library` + `midi_file` (what it
  plays), `midi_in`, `memory` (what's remembered per project), `keep` (recordings and session logs), `installed`.
  `main.cpp`: the commands (`targets`, `watch`, `play`, `grooves`, …) and the typed commands inside `play`.
- `helper/`: `juce-hotload-helper`, one process per plugin: loads one VST3, CLAP or Audio Unit (`au_plugin.mm`, macOS), renders offline or live, saves
  and restores state, and shows the plugin's editor in a window of its own (`ui_mac.mm`, `ui_win.cpp`, `ui_linux.cpp`). Its protocol
  is at the top of `helper/main.cpp`; events it sends unasked (`window_closed`, `space`) are handled in
  `Session::handle_events`.
- `window/main.mm`: the macOS app's front end and its native window; `ui/` draws the controls in it, from the GUI
  base copied into `third_party/stl_gui`. `src/panel_page.cpp` is the browser page used on Windows.
- `docs/`: `getting-started.md` (a newcomer's first plugin, checked against JUCE's CMake example) and
  `how-it-works.md`. Keep them true when behaviour changes.
- `tests/`: `test_main.cpp` (unit), `test_gui_controls.mm` (gui_tests, macOS) and Python suites driving the real binaries: `helper_test.py`, `live_test.py`,
  `chain_test.py`, with tiny CLAP fixtures, on miniaudio's null device.

## Build and test
```sh
cmake -S . -B build [-DJUCE_HOTLOAD_SIGN_IDENTITY=<codesigning identity or SHA-1>]
cmake --build build -j 10          # bound -j
ctest --test-dir build --output-on-failure
```
- Five suites: hotload_tests (~0.1 s), gui_tests (macOS), helper_tests (~1 s), live_tests (~70 s), chain_tests (~160 s). Run them all
  before calling a change done; `JUCE_HOTLOAD_TEST_VST3=path/to/X.vst3` adds a real VST3 to them.
- Without a signing identity the app is ad-hoc signed, and macOS asks for permissions again after each build.
- Windows is built by CI; say when a change wasn't built or run there.

## Working here
- The audio thread never allocates, locks or waits on a helper; a late block is dropped, not waited for.
- A plugin is untrusted: anything it does (crash, hang, print) must not take the app down. It runs in a helper,
  its printing goes to stderr so it can't corrupt the protocol, and a build that fails keeps the last one playing.
- MIDI files and other downloaded data are other people's data: parse defensively.
- Explicitly `#include` standard headers. Python: uv, not pip/venv.
- Commit only when asked; branch before committing on `main`. End commit messages with
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Stop only processes you started, by their pid; tell the person how to stop anything you start.
