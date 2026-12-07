#pragma once

#include <algorithm>
#include <cmath>

namespace sampler
{

// Per-track amplitude envelope (ADSR). Plain C++ so it can be unit tested.
//
// The defaults (no attack, full sustain, no release) leave a sound exactly as
// it was before envelopes existed.

constexpr float kMaxEnvelopeMs = 5000.0f; // attack, decay and release
constexpr float kDefaultAttackMs = 0.0f;
constexpr float kDefaultDecayMs = 0.0f;
constexpr float kDefaultSustain = 1.0f; // 0..1 of full level
constexpr float kDefaultReleaseMs = 0.0f;

inline float clampEnvelopeMs (float ms, float fallback = 0.0f) noexcept
{
    return std::isfinite (ms) ? std::clamp (ms, 0.0f, kMaxEnvelopeMs) : fallback;
}

inline float clampSustain (float s) noexcept
{
    return std::isfinite (s) ? std::clamp (s, 0.0f, 1.0f) : kDefaultSustain;
}

struct EnvelopeSettings
{
    float attackMs = kDefaultAttackMs;
    float decayMs = kDefaultDecayMs;
    float sustain = kDefaultSustain;
    float releaseMs = kDefaultReleaseMs;
};

inline EnvelopeSettings clampEnvelope (EnvelopeSettings e) noexcept
{
    return { clampEnvelopeMs (e.attackMs, kDefaultAttackMs), clampEnvelopeMs (e.decayMs, kDefaultDecayMs),
             clampSustain (e.sustain), clampEnvelopeMs (e.releaseMs, kDefaultReleaseMs) };
}

// Linear ADSR generator, one value per output frame. Audio thread only; never
// allocates. Attack rises 0 -> 1, decay falls 1 -> sustain, sustain holds
// until release, and release falls from wherever the level is to 0 over the
// release time.
class Envelope
{
public:
    enum class Stage { idle, attack, decay, sustain, release };

    // May be called while a note sounds (knob moves): each stage carries on
    // from its current level at the new rate.
    void setParameters (const EnvelopeSettings& settings, double sampleRate) noexcept
    {
        const auto e = clampEnvelope (settings);
        const double framesPerMs = (sampleRate > 0.0 ? sampleRate : 44100.0) / 1000.0;
        attackFrames = e.attackMs * framesPerMs;
        decayFrames = e.decayMs * framesPerMs;
        releaseFrames = e.releaseMs * framesPerMs;
        sustain = e.sustain;
        // A sustain knob move glides over ~5 ms, so it never clicks.
        sustainGlide = 1.0f / static_cast<float> (std::max (1.0, 5.0 * framesPerMs));
    }

    void noteOn() noexcept
    {
        level = 0.0f;
        stage = Stage::attack;
        if (attackFrames < 1.0)
            enterDecay (1.0f);
    }

    // Starts the release, lasting `frames` (from the current level to 0).
    void noteOff (double frames) noexcept
    {
        if (stage == Stage::idle || stage == Stage::release)
            return;
        stage = Stage::release;
        releaseStep = frames >= 1.0 ? static_cast<float> (level / frames) : level;
    }

    // Release over the set release time.
    void noteOff() noexcept { noteOff (releaseFrames); }

    // The level for this frame; then moves on by one frame.
    float next() noexcept
    {
        const float out = level;

        switch (stage)
        {
            case Stage::attack:
                level += static_cast<float> (1.0 / attackFrames);
                if (level >= 1.0f)
                    enterDecay (1.0f);
                break;

            case Stage::decay:
                level -= static_cast<float> ((1.0 - sustain) / decayFrames);
                if (level <= sustain)
                {
                    level = sustain;
                    stage = Stage::sustain;
                }
                break;

            case Stage::sustain:
                if (level < sustain)
                    level = std::min (sustain, level + sustainGlide);
                else if (level > sustain)
                    level = std::max (sustain, level - sustainGlide);
                break;

            case Stage::release:
                level -= releaseStep;
                if (level <= 0.0f)
                {
                    level = 0.0f;
                    stage = Stage::idle;
                }
                break;

            case Stage::idle:
                break;
        }

        return out;
    }

    // True once a release has reached silence.
    bool isFinished() const noexcept { return stage == Stage::idle; }
    bool isReleasing() const noexcept { return stage == Stage::release; }
    Stage getStage() const noexcept { return stage; }
    float getLevel() const noexcept { return level; }
    double getReleaseFrames() const noexcept { return releaseFrames; }

private:
    void enterDecay (float from) noexcept
    {
        level = from;
        if (decayFrames < 1.0 || level <= sustain)
        {
            level = std::min (level, sustain);
            stage = Stage::sustain;
        }
        else
        {
            stage = Stage::decay;
        }
    }

    Stage stage = Stage::idle;
    float level = 0.0f;
    float sustain = kDefaultSustain;
    float sustainGlide = 1.0f / 220.0f;
    float releaseStep = 0.0f;
    double attackFrames = 0.0, decayFrames = 0.0, releaseFrames = 0.0;
};

} // namespace sampler
