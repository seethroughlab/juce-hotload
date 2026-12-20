# Your first plugin with juce-hotload

This takes JUCE's own example plugin, plays it in juce-hotload, and has you hear a change a few seconds after you
make it. It takes about five minutes, most of it JUCE's first build.

You need:

- [juce-hotload](https://github.com/seethroughlab/juce-hotload/releases) (see the README's "Get it").
- Git, CMake 3.22 or later, and a C++ compiler: Xcode on macOS (or its command-line tools), Visual Studio 2022
  with "Desktop development with C++" on Windows.

## 1. Get JUCE and its example plugin

In a terminal, in a folder where you keep projects:

```
git clone --depth 1 https://github.com/juce-framework/JUCE.git
cp -R JUCE/examples/CMake/AudioPlugin MyPlugin
mv JUCE MyPlugin/JUCE
```

On Windows, run these in Git Bash, or copy the folders in Explorer. That gives you `MyPlugin`, a copy of JUCE's CMake plugin example, with JUCE inside it. Open
`MyPlugin/CMakeLists.txt` and take the `#` off this line, so CMake finds JUCE in the folder next to it:

```
add_subdirectory(JUCE)                    # If you've put JUCE in a subdirectory called JUCE
```

## 2. Build it once

```
cmake -S MyPlugin -B MyPlugin/build -DCMAKE_BUILD_TYPE=Debug
cmake --build MyPlugin/build --config Debug --target AudioPluginExample_VST3
```

The first build compiles JUCE and takes a minute or two. Later builds take seconds. `--target
AudioPluginExample_VST3` builds only the VST3, which is the one juce-hotload plays; leave it off to build every
format the example lists.

## 3. Play it

- **macOS:** open juce-hotload, choose **Open…** and pick the `MyPlugin` folder.
- **Windows, or a terminal on macOS:** `juce-hotload play MyPlugin`. On Windows the controls open in your browser.

juce-hotload finds the plugin from CMake itself, so there's nothing to pick, and opens the plugin's window. The
example is an effect that passes its input through unchanged, so you hear what juce-hotload plays into it: a test
pulse. For something more musical, pick an installed instrument on the **Plugins** side and choose **Play into your
effect**. In a terminal, `--input sine` or `--input noise` plays a steady tone instead.

## 4. Change it and build

Open `MyPlugin/PluginProcessor.cpp` and find `processBlock`. Near its end is a loop that does nothing yet:

```cpp
        auto* channelData = buffer.getWritePointer (channel);
        juce::ignoreUnused (channelData);
```

Replace those two lines with these, which make the sound four times quieter:

```cpp
        auto* channelData = buffer.getWritePointer (channel);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            channelData[i] *= 0.25f;
```

Build again, with the same command as in step 2, and leave juce-hotload playing. A few seconds later the sound gets
quieter without stopping. juce-hotload noticed the new build, loaded it next to the old one, gave it the old one's
settings and crossfaded to it. The footer says how long that took.

Try something you can hear better, such as `channelData[i] = std::tanh (8.0f * channelData[i]);` for distortion.
A build that doesn't compile changes nothing: the last good one keeps playing.

## 5. Change what you see

In `MyPlugin/PluginEditor.cpp`, change `"Hello World!"` in `paint` to something else and build. The plugin's
window shows the new build's editor, with the new text.

## Next

- **An instrument:** juce-hotload plays an instrument a pattern instead of a test signal.
  [`examples/demo-synth`](../examples/demo-synth) is a small JUCE synth ready to try, with two changes to make.
- **Patterns:** the library has 420 MIDI patterns by instrument and genre, and you can drop your own `.mid` files on
  the window.
- **Effects after it:** add installed effects to the chain to hear your plugin in context.
- **Your own project:** point juce-hotload at any CMake JUCE project or its build folder, or at a Projucer project's
  folder or `.jucer` file. For a Projucer project, build in Xcode or Visual Studio as usual: it plays the VST3.

[How juce-hotload works](how-it-works.md) explains what happens on each build.
