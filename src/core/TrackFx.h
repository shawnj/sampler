#pragma once

#include <algorithm>
#include <cmath>

namespace sampler
{

// Per-track pitch and filter. Plain C++ so it can be unit tested.

// --- Pitch ------------------------------------------------------------------
// Pitch works by resampling: the voice reads the sample faster or slower, so
// pitch and length change together (like a tape or a classic sampler).

constexpr float kMaxPitchSemitones = 24.0f;
constexpr float kMaxPitchCents = 100.0f;

inline float clampSemitones (float semis) noexcept
{
    return std::isfinite (semis) ? std::clamp (std::round (semis), -kMaxPitchSemitones, kMaxPitchSemitones) : 0.0f;
}

inline float clampCents (float cents) noexcept
{
    return std::isfinite (cents) ? std::clamp (cents, -kMaxPitchCents, kMaxPitchCents) : 0.0f;
}

// Playback-rate multiplier: +12 semitones = 2x, -12 = 0.5x.
inline double pitchRatio (float semitones, float cents) noexcept
{
    const double total = static_cast<double> (clampSemitones (semitones)) + static_cast<double> (clampCents (cents)) / 100.0;
    return std::pow (2.0, total / 12.0);
}

// --- Filter -----------------------------------------------------------------

// Values are stored in projects, so do not renumber.
enum class FilterType : int
{
    off = 0,
    lowPass = 1,
    highPass = 2,
    bandPass = 3
};

constexpr float kMinCutoffHz = 20.0f;
constexpr float kMaxCutoffHz = 20000.0f;
constexpr float kDefaultCutoffHz = 1000.0f;
constexpr float kDefaultResonance = 0.0f;

inline FilterType toFilterType (int value) noexcept
{
    return value >= 0 && value <= 3 ? static_cast<FilterType> (value) : FilterType::off;
}

inline float clampCutoff (float hz) noexcept
{
    return std::isfinite (hz) ? std::clamp (hz, kMinCutoffHz, kMaxCutoffHz) : kDefaultCutoffHz;
}

// 0 = no resonance (Q 0.707), 1 = strong resonance (Q ~20, short of self-oscillation).
inline float clampResonance (float res) noexcept
{
    return std::isfinite (res) ? std::clamp (res, 0.0f, 1.0f) : kDefaultResonance;
}

inline double resonanceToQ (float res) noexcept
{
    // Exponential, so the knob feels even across its travel.
    return 0.70710678 * std::pow (20.0 / 0.70710678, static_cast<double> (clampResonance (res)));
}

// Stereo state-variable filter (topology-preserving transform, after Andrew
// Simper / Cytomic). It stays stable when its cutoff moves every sample, so
// cutoff and resonance can glide without zipper noise. Cutoff glides in octaves
// and resonance glides linearly, both over ~20 ms. Changing the type
// crossfades from the old response to the new one over the same time, since
// the filter produces all responses from one state.
//
// Audio thread only; never allocates.
class TrackFilter
{
public:
    TrackFilter() noexcept { updateCoefficients(); }

    void prepare (double newSampleRate, double smoothSeconds = 0.02) noexcept
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
        smoothCoeff = 1.0 - std::exp (-1.0 / (sampleRate * smoothSeconds));
        fadeFrames = std::max (1, static_cast<int> (sampleRate * smoothSeconds));
        snap();
        reset();
    }

    void setParameters (FilterType type, float cutoffHz, float resonance) noexcept
    {
        targetLogCutoff = std::log2 (static_cast<double> (clampCutoff (cutoffHz)));
        targetRes = static_cast<double> (clampResonance (resonance));

        if (type != targetType)
        {
            // Start the crossfade from whatever is heard right now.
            previousType = fadeRemaining > 0 && fadePosition() < 0.5 ? previousType : targetType;
            targetType = type;
            fadeRemaining = fadeFrames;
        }
    }

    // Jump to the targets, e.g. while the track is silent.
    void snap() noexcept
    {
        logCutoff = targetLogCutoff;
        res = targetRes;
        previousType = targetType;
        fadeRemaining = 0;
        updateCoefficients();
    }

    // Clears the filter's memory (no ringing carried over).
    void reset() noexcept
    {
        for (auto& c : state)
            c = {};
    }

    // Filters one stereo frame in place.
    void process (float& left, float& right) noexcept
    {
        if (targetType == FilterType::off && fadeRemaining == 0)
        {
            // Keep the parameters gliding so a later switch starts in the right place.
            glide();
            return;
        }

        glide();

        float fade = 1.0f;
        if (fadeRemaining > 0)
        {
            fade = static_cast<float> (fadePosition());
            --fadeRemaining;
            if (fadeRemaining == 0)
                previousType = targetType;
        }

        left = processChannel (state[0], left, fade);
        right = processChannel (state[1], right, fade);
    }

    FilterType getType() const noexcept { return targetType; }
    double getCurrentCutoff() const noexcept { return std::exp2 (logCutoff); }
    bool isGliding() const noexcept
    {
        return fadeRemaining > 0 || std::abs (logCutoff - targetLogCutoff) > 1.0e-4 || std::abs (res - targetRes) > 1.0e-4;
    }

private:
    struct ChannelState
    {
        double ic1 = 0.0, ic2 = 0.0;
    };

    double fadePosition() const noexcept
    {
        return 1.0 - static_cast<double> (fadeRemaining) / static_cast<double> (fadeFrames);
    }

    void glide() noexcept
    {
        if (std::abs (logCutoff - targetLogCutoff) > 1.0e-6 || std::abs (res - targetRes) > 1.0e-6)
        {
            logCutoff += (targetLogCutoff - logCutoff) * smoothCoeff;
            res += (targetRes - res) * smoothCoeff;
            updateCoefficients();
        }
    }

    void updateCoefficients() noexcept
    {
        constexpr double pi = 3.14159265358979323846;
        // Keep the cutoff safely below Nyquist at any device rate.
        const double hz = std::min (std::exp2 (logCutoff), sampleRate * 0.45);
        const double g = std::tan (pi * hz / sampleRate);
        k = 1.0 / resonanceToQ (static_cast<float> (res));
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    double select (FilterType type, double in, double low, double band, double high) noexcept
    {
        switch (type)
        {
            case FilterType::lowPass: return low;
            case FilterType::highPass: return high;
            case FilterType::bandPass: return k * band; // unity gain at the peak
            case FilterType::off: break;
        }
        return in;
    }

    float processChannel (ChannelState& s, float input, float fade) noexcept
    {
        const double v0 = static_cast<double> (input);
        const double v3 = v0 - s.ic2;
        const double v1 = a1 * s.ic1 + a2 * v3;
        const double v2 = s.ic2 + a2 * s.ic1 + a3 * v3;
        s.ic1 = 2.0 * v1 - s.ic1;
        s.ic2 = 2.0 * v2 - s.ic2;

        const double low = v2, band = v1, high = v0 - k * v1 - v2;
        const double now = select (targetType, v0, low, band, high);
        if (fade >= 1.0f)
            return static_cast<float> (now);

        const double before = select (previousType, v0, low, band, high);
        return static_cast<float> (before + (now - before) * static_cast<double> (fade));
    }

    double sampleRate = 44100.0;
    double smoothCoeff = 0.001;
    int fadeFrames = 882, fadeRemaining = 0;

    FilterType targetType = FilterType::off, previousType = FilterType::off;
    double targetLogCutoff = std::log2 (static_cast<double> (kDefaultCutoffHz)), logCutoff = targetLogCutoff;
    double targetRes = kDefaultResonance, res = targetRes;
    double k = 1.41421356, a1 = 1.0, a2 = 0.0, a3 = 0.0;

    ChannelState state[2];
};

} // namespace sampler
