#pragma once

#include <algorithm>
#include <cmath>

namespace sampler
{

// Per-track volume and pan. Plain C++ so it can be unit tested.

constexpr float kMinVolumeDb = -60.0f; // at or below this the track is silent
constexpr float kMaxVolumeDb = 6.0f;
constexpr float kDefaultVolumeDb = 0.0f;

inline float clampVolumeDb (float db) noexcept
{
    return std::isfinite (db) ? std::clamp (db, kMinVolumeDb, kMaxVolumeDb) : kDefaultVolumeDb;
}

// -1 = hard left, 0 = centre, +1 = hard right.
inline float clampPan (float pan) noexcept
{
    return std::isfinite (pan) ? std::clamp (pan, -1.0f, 1.0f) : 0.0f;
}

// Linear gain for a volume in dB. The bottom of the range is silence.
inline float dbToGain (float db) noexcept
{
    db = clampVolumeDb (db);
    return db <= kMinVolumeDb ? 0.0f : std::pow (10.0f, db / 20.0f);
}

// Mute and solo. When any track is soloed, only soloed tracks are heard.
// Mute always wins: a track that is both muted and soloed stays silent.
inline bool isTrackAudible (bool muted, bool soloed, bool anySoloed) noexcept
{
    return ! muted && (soloed || ! anySoloed);
}

struct StereoGain
{
    float left = 1.0f;
    float right = 1.0f;
};

// Constant-power pan law: left^2 + right^2 stays the same at every position,
// so a sound keeps the same loudness as it moves across. It is scaled so the
// centre is unity gain on both sides, which keeps existing projects sounding
// exactly as before; hard left or right is +3 dB on that side.
inline StereoGain panGains (float pan) noexcept
{
    constexpr float halfPi = 1.57079632679f;
    constexpr float sqrt2 = 1.41421356237f;
    const float angle = (clampPan (pan) + 1.0f) * 0.5f * halfPi; // 0 .. pi/2
    return { sqrt2 * std::cos (angle), sqrt2 * std::sin (angle) };
}

// Final left/right gains for a track.
inline StereoGain trackGains (float volumeDb, float pan) noexcept
{
    const float g = dbToGain (volumeDb);
    const auto p = panGains (pan);
    return { g * p.left, g * p.right };
}

// Moves a stereo gain linearly to a new target over a fixed time, so knob
// moves do not click (no zipper noise). Audio thread only; never allocates.
class GainRamp
{
public:
    void prepare (double sampleRate, double rampSeconds = 0.02) noexcept
    {
        rampFrames = std::max (1, static_cast<int> (sampleRate * rampSeconds));
        snap();
    }

    void setTarget (StereoGain g) noexcept
    {
        // Same target: keep any ramp in progress going rather than restarting it.
        if (std::abs (g.left - target.left) < 1.0e-7f && std::abs (g.right - target.right) < 1.0e-7f)
            return;

        target = g;
        remaining = rampFrames;
        stepL = (target.left - current.left) / static_cast<float> (rampFrames);
        stepR = (target.right - current.right) / static_cast<float> (rampFrames);
    }

    // Jump straight to the target, e.g. while the track is silent.
    void snap() noexcept
    {
        current = target;
        remaining = 0;
    }

    // The gain for the next frame.
    StereoGain next() noexcept
    {
        if (remaining > 0)
        {
            if (--remaining == 0)
                current = target;
            else
                current = { current.left + stepL, current.right + stepR };
        }
        return current;
    }

    StereoGain getCurrent() const noexcept { return current; }
    StereoGain getTarget() const noexcept { return target; }
    bool isRamping() const noexcept { return remaining > 0; }

private:
    StereoGain current, target;
    float stepL = 0.0f, stepR = 0.0f;
    int remaining = 0;
    int rampFrames = 882;
};

} // namespace sampler
