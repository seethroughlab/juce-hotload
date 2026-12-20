# juce-hotload

A hot-reload host for JUCE plugin development: open your project once, then every build is picked up and played,
on macOS, Windows and Linux. The host itself works with any VST3 or CLAP plugin, and Audio Units on macOS; finding your plugin from the project is
JUCE-aware.

juce-hotload is an independent community project, not affiliated with or endorsed by JUCE or Raw Material Software.

New to JUCE? [Your first plugin with juce-hotload](docs/getting-started.md) takes JUCE's own example plugin from
download to hearing your first change, in about five minutes. [How it works](docs/how-it-works.md) explains what
happens on each build, and [CONTRIBUTING](CONTRIBUTING.md) how to build it, test it and report a problem.

## Get it

Download the latest release from [Releases](https://github.com/seethroughlab/juce-hotload/releases):

- **macOS 14.4 or later** (Apple silicon or Intel): open `juce-hotload-<version>-macOS.dmg` and drag
  **juce-hotload** to Applications. Open it, then choose your project's folder (or a build folder) with **Open…**.
  It plays your plugin and reloads it each time you build. `juce-hotload.app/Contents/Helpers/juce-hotload` is the
  same tool for the terminal (below).
- **Windows 10 or later** (64-bit): unzip `juce-hotload-<version>-Windows.zip` anywhere and run
  `juce-hotload.exe play path\to\your\project` from a terminal. The controls open in your browser. The Windows
  programs are being set up for code signing through SignPath Foundation ([code signing policy](CODE_SIGNING_POLICY.md));
  until a release is signed, Windows may warn that it is from an unknown publisher.
- **Linux** (x86_64 or ARM64, glibc 2.34 or later: Ubuntu 22.04, Debian 12, Fedora 35 and newer):
  unpack `juce-hotload-<version>-Linux-<arch>.tar.gz` anywhere and run
  `./juce-hotload play path/to/your/project`. The controls open in your browser. It plays through ALSA (or
  PulseAudio or PipeWire, through their ALSA support), hears MIDI devices through the ALSA sequencer, and shows
  plugin windows on X11 (on Wayland, through XWayland). Or build it (below).

The first time, juce-hotload makes a MIDI library in `Music/juce-hotload/MIDI` (in your home folder) with 420
patterns by instrument and genre; drop your own `.mid` files on the window, or into that folder, to add to it.
It keeps its settings in your user folder and sends nothing anywhere: its controls talk to it on your own
computer only.

## What it does now

- **Finds your plugin targets from CMake itself.** Point it at your project folder (or a build folder). It asks
  CMake for its code model through the [File API](https://cmake.org/cmake/help/latest/manual/cmake-file-api.7.html),
  so every VST3, CLAP, AU and Standalone output of every configuration is known by its real path, with no
  scanning and no picking files. Build folders up to two levels down (`build/`, `cmake-build-debug/`,
  `out/build/x64-Debug/`) are found when their source is your project.
- **Projucer projects too.** With no CMake build folder, it reads your `.jucer` file and works out where Xcode
  (macOS) or Visual Studio (Windows) builds each configuration's plugin, by the Projucer's own rules, including a
  custom binary path or target name. Build in your IDE as usual. The Projucer can't build CLAP, so it plays the VST3.
- **Reads a VST3's identity without loading it**, from the `moduleinfo.json` JUCE writes into the bundle.
- **Notices finished builds.** `watch` reports a build once its files have changed and then stayed still (JUCE
  writes several files, and rewrites `moduleinfo.json` after the link).

- **Loads each build in its own process.** `juce-hotload-helper` loads one VST3, CLAP or (on macOS) Audio Unit, renders it offline, and
  saves and restores its state, driven by one JSON object per line on stdin/stdout. A new build gets a new helper:
  plugin code is never unloaded in place. Anything the plugin prints goes to stderr, never into the protocol.
- **Plays Audio Units too (macOS).** `--format au`, or a project that builds only an AU, plays its `.component`.
  It's loaded straight from the build, registered in the helper's process only, so it's never installed and
  never cached by macOS between builds.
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
  to the host. An effect gets a test signal (`pulse` on every beat, `sine`, `noise`), or **live input**: your microphone or an
  instrument plugged into the sound card, opened only while you choose it. Switch between them while it plays (the
  buttons on the first card, or `input live`).
- **Has a library of drum grooves.** Two dozen of them, from sparse to dense, straight to swung, in 3, 4, 5 and 7,
  all on eight core GM drum notes (`juce-hotload grooves` lists them). Start on one with `--pattern broken`, then
  type while it plays, each followed by Enter: `]` next, `[` previous, `groove waltz`, `tempo 140` (kept for every
  groove; `tempo auto` to undo), `vary` (each repeat a little different, with fills; or start with `--vary`). The
  change lands on the next bar line.
- **Shows the chain and the notes.** `play` opens a window (macOS; a page in your browser elsewhere, or with
  `--browser`) laid out like a DAW's: a transport bar (pause, tempo, bar and beat, transpose, MIDI in, Save last
  5 min), a browser of what to play on the left, the notes going in, and the chain along the bottom, from what
  feeds your plugin through your plugin and its effects to the output, with each one's CPU and a level meter. Add,
  bypass, move and remove effects there, and play drums or notes from it. Everything on it is also a typed command.
  `--no-panel` leaves it out. Space pauses and plays, there or in a plugin's window (unless the plugin uses space).
- **Has a browser of your plugins.** The window's **Plugins** side (or **+ Add effect** in the chain) lists your
  installed effects by category (Reverb, Delay, Dynamics…), with the ones you added recently and the ones you
  starred. Double-click one to add it, or drag it to a place in the chain; with an effect, **Instruments** lists
  what can play into it. To sort them, juce-hotload reads each plugin's description once, each in its own helper
  so one that crashes takes nothing with it, and keeps what it read for next time. Many plugins say only that they
  are an effect, so the category often comes from the name; the rest are under Other. `juce-hotload plugins` lists
  them all. A bundle that holds several plugins (Serum 2 and Serum 2 FX) lists each; typed, `add Serum2 --id ID`
  picks one, with the ID `juce-hotload plugins --json` shows.
- **Hears your keyboard and pads.** Notes from every MIDI device play on top of the beat (`groove none` for just
  you); plug one in at any time. `midi` lists them, `midi 2` hears only that one, `midi off` none. Notes only for
  now: no pitch bend, aftertouch or controllers.
- **Plays from a MIDI library you can see.** `~/Music/juce-hotload/MIDI` starts with a folder for each kind of
  part (Drums, Bass, Chords, Arps, Leads, Pads), a few short phrases in each, written for juce-hotload; add your own
  files and folders in Finder, delete what you don't want. The window's **What it plays** has a tab for each folder,
  with the built-in patterns that fit it (the grooves under Drums, `chord`, `arp` and `bass` under theirs, the test
  patterns under Checks); it opens on Drums for a drum plugin, Chords for anything else, then on what you played
  last. Files dropped on the window go in the folder of the tab shown. Typed: `files` lists them, `load Bass/Walking`
  (or any file's path; `--midi FILE` at the start), `library` shows the folder. Files loop in whole bars at their own
  tempo; `channel 10` plays one channel; tempo changes inside a file are not followed.
- **Transposes.** `transpose -3` (or Transpose on the window) moves what plays by semitones, for a bass line or a
  chord file to suit your instrument's range; drums are never transposed. It is remembered with the beat.
- **Puts an instrument before your effect.** `instrument NAME` (or the page, or `--instrument NAME`) plays an
  installed instrument into the effect you are building, in place of the test signal. It is remembered, with its
  settings; `instrument off` takes it out.
- **Is an app, too (macOS).** The build makes `juce-hotload.app`: drag it to Applications, open it, and choose your
  project's folder (or a built `.vst3` or `.clap`), or drop one on its icon. No terminal needed. Closing its window
  leaves the sound playing; Cmd-Q stops it. To keep macOS from asking for permissions again after each build, sign it
  as yourself: `-DJUCE_HOTLOAD_SIGN_IDENTITY="<identity>"`.
- **Keeps the last five minutes you heard.** `save` (or **Save that** on the page) writes them as a WAV file in
  `Music/juce-hotload`; `save 1` only the last minute. When you quit, the end of the session is kept as
  "<plugin> last session.wav", replaced each time.
- **Picks up where you left off.** The plugin's settings, the chain and the beat come back the next time. `--fresh` starts
  without them.
- **Writes a log of each session**: the beats, chain changes, reloads and late blocks, with their times, in the `logs`
  folder beside the remembered sessions (macOS: `~/Library/Application Support/juce-hotload/logs`). The last 50 are
  kept, and nothing is sent anywhere.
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
- **Changes the effects while it plays.** Type a command and Enter in the `play` terminal (`help` lists them):

  ```
  chain             the effects, in order, each bypassed or not, its window, its share of the block
  add NAME          an installed effect, by part of its name (or its full path), at the end
  add POS NAME      the same, as effect POS
  remove N          effect N out of the chain
  bypass N          effect N off, or on again
  move N M          effect N to place M
  open N            effect N's window
  w                 every window that is closed
  quit (or q)       stop playing, as Ctrl-C does
  ```

  `add` looks in the standard folders: `/Library/Audio/Plug-Ins/{VST3,CLAP}` and `~/Library/Audio/Plug-Ins/...`
  (macOS), `%CommonProgramFiles%\{VST3,CLAP}` and `%LOCALAPPDATA%\Programs\Common\{VST3,CLAP}` (Windows), a
  few folders down; `JUCE_HOTLOAD_PLUGIN_PATH` (folders separated by `:`, or `;` on Windows) replaces them. A name
  matched exactly wins; when several effects match, they are listed and none is added (a name in both formats
  and nothing else gives the VST3). An instrument is refused. The new effect is loaded in its own helper first,
  then put in the chain at a block boundary with a fade out and in of up to 3 ms each; your plugin is never reloaded or
  interrupted, and the chain carries on through every build. With `--json` each command's result is an event
  too: `chain`, `effect_added`, `effect_removed`, `effect_bypass`, `effect_moved`, `help`, and
  `command_error` (with `matches` when a name is ambiguous).
- **Remembers, per project,** where the plugin's window was and the effect chain as you left it: its order, what
  is bypassed, each effect's settings and window. The next `play` of the project with no `--then` starts with
  that chain; `--then` replaces it (an effect given that was in it, matched by its path and plugin ID, still gets
  its settings back, as does an effect removed and added again). They are kept in one JSON file per project in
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

C++20, CMake 3.22+, Python 3 for the tests; macOS 14.4 or later, Windows 10 or later, or Linux with the ALSA
and X11 development packages (on Ubuntu: `sudo apt-get install build-essential cmake python3 libasound2-dev
libx11-dev xvfb`; the window tests need a display, so run them as `xvfb-run -a ctest --test-dir build` without one). Dependencies, fetched at
configure: [nlohmann/json](https://github.com/nlohmann/json), the
[VST3 SDK](https://github.com/steinbergmedia/vst3sdk)'s interfaces and the [CLAP](https://github.com/free-audio/clap)
headers (all MIT), and [miniaudio](https://github.com/mackron/miniaudio) for the sound card (public domain or
MIT-0). The tests include a tiny CLAP synth and a tiny CLAP gain effect and play them on miniaudio's null device,
so they need no third-party plugin and no sound card (the window tests open real, empty windows); `JUCE_HOTLOAD_TEST_VST3=path/to/X.vst3` adds a VST3 to them.

## Not yet

- Pitch bend, mod wheel and other controllers from a MIDI keyboard: only notes for now.
- Installed Audio Units in the effect chain: your own plugin can be an Audio Unit, but the chain takes VST3 and CLAP.
- The native window on Windows and Linux: the controls are a page in your browser there.

Ideas and requests are welcome as [issues](https://github.com/seethroughlab/juce-hotload/issues).

## Code signing policy

The macOS app is signed and notarized with an Apple Developer ID. For the Windows programs: free code signing
provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/)
(being set up). What is signed, how, by whom, and the privacy statement are in the
[code signing policy](CODE_SIGNING_POLICY.md).

## Licence

MIT.
