#pragma once
// Change these while juce-hotload plays the synth, build, and hear (and see) the new build a moment later.
// The cutoff knob's setting carries over from build to build.

#include <cstdint>

enum class Wave { sine, triangle, saw, square };

inline constexpr Wave kWave = Wave::sine;            // try Wave::saw
inline constexpr std::uint32_t kColour = 0xff3b82f6; // the window's colour (ARGB); try 0xfff97316
inline constexpr float kRelease = 0.3f;              // seconds a note takes to fade once let go
