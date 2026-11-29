#pragma once

#include <cmath>
#include <cstdint>

namespace sampler
{

// Note value of one step in a lane. The enum value is the denominator
// (a quarter note is 1/4, an eighth 1/8, a sixteenth 1/16).
enum class NoteValue : int
{
    quarter = 4,
    eighth = 8,
    sixteenth = 16
};

constexpr int kMinBpm = 20;
constexpr int kMaxBpm = 300;
constexpr int kMinSteps = 1;
constexpr int kMaxSteps = 32;

// Number of steps that fill one 4/4 bar at the given note value.
constexpr int stepsPerBar (NoteValue nv) noexcept
{
    return static_cast<int> (nv);
}

// Length of one step in seconds: a quarter note lasts 60 / bpm seconds, and
// a 1/N note lasts 4/N of that.
inline double stepLengthSeconds (double bpm, NoteValue nv) noexcept
{
    return (60.0 / bpm) * (4.0 / static_cast<double> (nv));
}

// Length of one step in (fractional) samples. Keep the fraction and
// accumulate it, so long patterns do not drift from the tempo.
inline double stepLengthSamples (double bpm, NoteValue nv, double sampleRate) noexcept
{
    return stepLengthSeconds (bpm, nv) * sampleRate;
}

// Sample position (rounded down) at which a given step starts, counted from
// the start of playback. Computing from the step index rather than adding
// rounded lengths keeps every lane locked to the same grid.
inline int64_t stepStartSample (int64_t stepIndex, double bpm, NoteValue nv, double sampleRate) noexcept
{
    // Convert to beats first: step boundaries that coincide across lanes then
    // give the exact same double, and so the exact same sample.
    const double beats = static_cast<double> (stepIndex) * 4.0 / static_cast<double> (nv);
    return static_cast<int64_t> (std::floor (beats * (60.0 / bpm) * sampleRate));
}

constexpr int clampSteps (int steps) noexcept
{
    return steps < kMinSteps ? kMinSteps : (steps > kMaxSteps ? kMaxSteps : steps);
}

constexpr double clampBpm (double bpm) noexcept
{
    return bpm < kMinBpm ? kMinBpm : (bpm > kMaxBpm ? kMaxBpm : bpm);
}

} // namespace sampler
