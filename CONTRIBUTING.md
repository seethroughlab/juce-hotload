# Contributing to juce-hotload

Thanks for helping. Bug reports, plugins that misbehave, fixes and ideas are all welcome.

## Reporting a problem

Open an issue on GitHub. These help most:

- Your system: macOS or Windows, and its version.
- The plugin: its name, version and format (VST3 or CLAP), and whether it's your own or a third-party one.
- What you did and what happened. A plugin that won't load, crashes or plays late blocks is worth reporting even
  if it isn't yours: juce-hotload should cope with every plugin.
- The output of the same run in a terminal with `--json`, for example
  `juce-hotload play path/to/project --json > run.log`. It holds the plugin's paths and your project's name, so
  look it over before attaching it.
- On macOS, a crash report from Console (`Crash Reports`, named `juce-hotload` or `juce-hotload-helper`), if there is
  one.

## Building

```
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

You need C++20, CMake 3.22 or later and Python 3 (for the tests). macOS 14.4 or later with Xcode, or Windows 10 or
later with Visual Studio 2022. The other dependencies are fetched when CMake configures.

On macOS, pass `-DJUCE_HOTLOAD_SIGN_IDENTITY=<your codesigning identity>` to sign with your own certificate.
Without it the app is signed ad hoc, and macOS asks for permissions again after each build.

## Tests

`ctest` runs these suites:

| Suite | What it checks | Time |
| --- | --- | --- |
| `hotload_tests` | Unit tests: discovery, build watching, patterns, MIDI files, the library | under a second |
| `helper_tests` | The helper: loading, rendering, saving and restoring state | about 1 s |
| `live_tests` | Playing live, reloading while playing, crashes, the controls' local connection | about 70 s |
| `chain_tests` | Effects after the plugin: adding, removing, reordering, bypassing | about 160 s |
| `gui_tests` | The native controls (macOS only) | a few seconds |

The tests play tiny CLAP plugins built with the project on a silent audio device, so they need no third-party
plugins and no sound card. Set `JUCE_HOTLOAD_TEST_VST3=path/to/Some.vst3` to add a real VST3 to them.

Run them all before sending a change. CI runs them on macOS and Windows for every pull request.

## How the code is laid out

[How juce-hotload works](docs/how-it-works.md) describes the design. Briefly:

- `src/`: the app. Finding plugins (`discovery`), noticing builds (`watch`), the audio path (`ipc`, `live`), the
  session (`session`), what it plays (`pattern`, `grooves`, `library`, `midi_file`) and the commands (`main.cpp`).
- `helper/`: the helper that loads one plugin (`vst3_plugin`, `clap_plugin`), and shows its window (`ui_mac.mm`,
  `ui_win.cpp`).
- `ui/` and `window/`: the native window on macOS. `src/panel_page.cpp` is the controls page used in the browser on
  Windows.
- `third_party/`: code copied in, with its licences.
- `tools/`: the MIDI library generator and the release scripts.

## Rules the code keeps

- **The audio thread never allocates, locks or waits on a helper.** A late block is dropped, not waited for.
- **A plugin is untrusted.** Nothing it does, whether crashing, hanging or printing, may take the app down. That's
  why each plugin runs in a helper, why its output goes to stderr and why a failed build keeps the last one
  playing.
- **Downloaded data is untrusted too.** Parse MIDI files and anything else from outside defensively.
- **Include the standard headers you use**, so the code builds with every compiler.
- **Keep it small.** juce-hotload is a host for hearing a plugin while you change it, not a DAW.

## Pull requests

- Keep each pull request to one change, with a test where one fits.
- Say what you tested on, and if a change wasn't built or run on one of the platforms.
- Contributions are under the project's MIT licence.
