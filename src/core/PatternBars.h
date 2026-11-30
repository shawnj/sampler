#pragma once

#include "Timing.h"

#include <cstdint>

namespace sampler
{

// Pattern length in bars (1 or 2) for a lane. Plain C++ so it can be unit tested.
//
// The bar count is not stored anywhere: it follows from the lane's step count
// and note value. 32 sixteenths is 2 bars, 8 eighths is 1 bar, and a step
// count that is not a whole 1 or 2 bars (say 5 eighths) is "custom". Projects
// already save the step count, so the bar count comes back with them, and
// older projects load exactly as before.

constexpr int kMinBars = 1;
constexpr int kMaxBars = 2;
constexpr int kCustomBars = 0;

constexpr int clampBars (int bars) noexcept
{
    return bars < kMinBars ? kMinBars : (bars > kMaxBars ? kMaxBars : bars);
}

constexpr int stepsForBars (int bars, NoteValue nv) noexcept
{
    return clampSteps (clampBars (bars) * stepsPerBar (nv));
}

// 1 or 2 when numSteps is exactly that many bars at nv, otherwise kCustomBars.
constexpr int barsForSteps (int numSteps, NoteValue nv) noexcept
{
    for (int bars = kMinBars; bars <= kMaxBars; ++bars)
        if (numSteps == stepsForBars (bars, nv))
            return bars;
    return kCustomBars;
}

constexpr uint32_t lowBits (int numSteps) noexcept
{
    return numSteps >= 32 ? 0xffffffffu : ((1u << static_cast<unsigned> (numSteps)) - 1u);
}

struct LanePattern
{
    int numSteps = 16;
    uint32_t stepMask = 0;
};

// Sets a lane to a number of bars at its note value.
//
// Going from 1 bar to 2 copies bar 1 into bar 2, so the lane sounds the same
// until you change bar 2. Going from 2 bars to 1 keeps bar 1. From a custom
// length, the steps that still fit are kept and any new ones start empty.
constexpr LanePattern setLaneBars (int numSteps, uint32_t stepMask, NoteValue nv, int bars) noexcept
{
    numSteps = clampSteps (numSteps);
    stepMask &= lowBits (numSteps);

    const int target = stepsForBars (bars, nv);
    const int oneBar = stepsForBars (1, nv);

    if (numSteps == oneBar && target == 2 * oneBar)
        return { target, stepMask | (stepMask << static_cast<unsigned> (oneBar)) };

    return { target, stepMask & lowBits (target) };
}

} // namespace sampler
