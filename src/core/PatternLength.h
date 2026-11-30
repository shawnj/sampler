#pragma once

#include "Timing.h"

#include <cstdint>
#include <numeric>

namespace sampler
{

// How long a pattern is, for export. Plain C++ so it can be unit tested.
//
// Lanes can have different lengths (5 eighths against 16 sixteenths, say), so
// the whole pattern only repeats once every lane is back at its first step:
// the least common multiple of the lane lengths. Lengths are counted in
// sixteenth notes, the shortest step there is, so they are always whole numbers.

constexpr int kMaxExportBars = 64;
constexpr int64_t kSixteenthsPerBar = 16;
constexpr int64_t kMaxExportSixteenths = kMaxExportBars * kSixteenthsPerBar;

constexpr int64_t laneSixteenths (int numSteps, NoteValue nv) noexcept
{
    return static_cast<int64_t> (clampSteps (numSteps)) * (16 / static_cast<int64_t> (nv));
}

struct LaneLength
{
    int numSteps = 16;
    NoteValue noteValue = NoteValue::sixteenth;
    bool counts = true; // false: the lane is silent, so it does not set the length
};

struct CycleLength
{
    int64_t sixteenths = kSixteenthsPerBar;
    bool capped = false; // the true cycle is longer than kMaxExportBars
};

// One full cycle of the lanes that count. With none, one bar.
template <typename Lanes>
CycleLength patternCycle (const Lanes& lanes) noexcept
{
    int64_t cycle = 0;
    for (const LaneLength& lane : lanes)
    {
        if (! lane.counts)
            continue;

        const auto len = laneSixteenths (lane.numSteps, lane.noteValue);
        cycle = cycle == 0 ? len : std::lcm (cycle, len);
        if (cycle > kMaxExportSixteenths)
            return { kMaxExportSixteenths, true };
    }
    return { cycle == 0 ? kSixteenthsPerBar : cycle, false };
}

constexpr int clampExportBars (int bars) noexcept
{
    return bars < 1 ? 1 : (bars > kMaxExportBars ? kMaxExportBars : bars);
}

// Number of frames in a stretch of sixteenths. It uses the same grid as the
// sequencer, so a rendered cycle ends exactly where the next one would start
// and the file loops without a gap or overlap.
inline int64_t sixteenthsToFrames (int64_t sixteenths, double bpm, double sampleRate) noexcept
{
    return stepStartSample (sixteenths, clampBpm (bpm), NoteValue::sixteenth, sampleRate);
}

} // namespace sampler
