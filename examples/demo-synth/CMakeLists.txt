# A tiny JUCE synth to try juce-hotload with: build it, open this folder in juce-hotload, then change
# src/Sound.h and build again.
#
#   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
#   cmake --build build
#
# JUCE is downloaded at configure; -DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE uses a copy you already have.
cmake_minimum_required(VERSION 3.22)
project(DemoSynth VERSION 1.0.0)
set(CMAKE_CXX_STANDARD 20)

include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.7 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(DemoSynth
    COMPANY_NAME "juce-hotload examples"
    PLUGIN_MANUFACTURER_CODE Jhlx
    PLUGIN_CODE Dmsy
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    FORMATS VST3
    PRODUCT_NAME "Demo Synth"
    COPY_PLUGIN_AFTER_BUILD FALSE)   # juce-hotload plays the build where it lands

target_sources(DemoSynth PRIVATE src/Plugin.cpp)
target_compile_definitions(DemoSynth PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(DemoSynth PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
