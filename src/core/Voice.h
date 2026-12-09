#pragma once

#include "Envelope.h"
#include "Mixer.h"
#include "TrackFx.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sampler
{

// The playable part of a sample, in source-file sample frames.
// One-shot plays start -> end once. Loop plays start -> loopEnd, then repeats
// loopStart -> loopEnd until stopped.
struct Region
{
    double start = 0.0;
    double end = 0.0;
    double loopStart = 0.0;
    double loopEnd = 0.0;
    bool loop = false;
};

// Smallest region the markers may form, in frames, so a region never
// collapses to zero length.
constexpr double kMinRegionFrames = 16.0;

// Clamp and order a region so that
//   0 <= start < end <= length and start <= loopStart < loopEnd <= end.
inline Region normaliseRegion (Region r, double length) noexcept
{
    if (length <= kMinRegionFrames)
        return { 0.0, std::max (0.0, length), 0.0, std::max (0.0, length), r.loop };

    r.start = std::clamp (r.start, 0.0, length - kMinRegionFrames);
    r.end = std::clamp (r.end, r.start + kMinRegionFrames, length);
    r.loopStart = std::clamp (r.loopStart, r.start, r.end - kMinRegionFrames);
    r.loopEnd = std::clamp (r.loopEnd, r.loopStart + kMinRegionFrames, r.end);
    return r;
}

// One playing instance of a sample. Plain C++ so it can be unit tested; the
// audio thread owns it and nothing here allocates or locks.
class Voice
{
public:
    // increment = source sample rate / output sample rate, so files play at
    // their original pitch whatever the device rate is.
    void trigger (const Region& region, double increment, float gain) noexcept
    {
        position = region.start;
        step = increment > 0.0 ? increment : 1.0;
        level = gain;
        fadeRemaining = -1;
        active = true;
        envelope.noteOn();
    }

    // The track's ADSR, in output frames. May change while the voice plays.
    void setEnvelope (const EnvelopeSettings& settings, double outputSampleRate) noexcept
    {
        envelope.setParameters (settings, outputSampleRate);
    }

    // Note-off: starts the envelope's release (the engine sends it only to
    // looping tracks; one-shots play to their end). With no release time set it
    // stops with the same short fade as stop(), so it never clicks.
    void release() noexcept
    {
        if (! active || fadeRemaining >= 0)
            return;
        if (envelope.getReleaseFrames() < static_cast<double> (kFadeFrames))
            stop();
        else
            envelope.noteOff();
    }

    // Stop with a short fade so it does not click.
    void stop() noexcept
    {
        if (active && fadeRemaining < 0)
            fadeRemaining = kFadeFrames;
    }

    void kill() noexcept { active = false; }

    // Changes the playback rate while playing (pitch knob moves). The read
    // position carries on from where it is, so this never clicks.
    void setIncrement (double increment) noexcept
    {
        if (increment > 0.0)
            step = increment;
    }

    bool isActive() const noexcept { return active; }
    double getPosition() const noexcept { return position; }

    // Moves the read position (a new stretched copy of the sample replaced
    // the one it was reading). The next render carries on from there.
    void setPosition (double newPosition) noexcept { position = newPosition; }

    // Adds numFrames of output to out[0..numOut). A mono source plays on both
    // outputs; a stereo source plays left/right. The region is passed on every
    // call so marker edits take effect while the voice plays. If filter is
    // given, each frame goes through it before the mix. If mix is given, it
    // supplies the track's left/right gain for each frame played.
    //
    // The envelope shapes every frame. A one-shot ignores note-off,, so in one-shot mode the release instead
    // fades out the end of the sample: the last `release` of it, up to End,
    // fades to silence. Loops release on note-off.
    void render (const float* const* source, int sourceChannels, int64_t sourceLength,
                 float* const* out, int numOut, int numFrames, const Region& region,
                 GainRamp* mix = nullptr, TrackFilter* filter = nullptr) noexcept
    {
        if (! active || source == nullptr || sourceChannels <= 0 || sourceLength <= 0)
        {
            active = false;
            return;
        }

        const double length = static_cast<double> (sourceLength);
        const double loopLength = region.loopEnd - region.loopStart;
        const bool looping = region.loop && loopLength > 0.0;
        const double hardEnd = std::min (looping ? region.loopEnd : region.end, length);

        for (int i = 0; i < numFrames; ++i)
        {
            if (looping && position >= region.loopEnd)
                position = region.loopStart + std::fmod (position - region.loopEnd, loopLength);

            if (position >= hardEnd || position < 0.0)
            {
                active = false;
                return;
            }

            float gain = level * envelope.next();
            if (envelope.isFinished())
            {
                active = false;
                return;
            }

            // One-shot: fade into End over the release time.
            if (! looping)
            {
                const double releaseFrames = envelope.getReleaseFrames();
                const double framesLeft = (hardEnd - position) / step;
                if (releaseFrames >= 1.0 && framesLeft < releaseFrames)
                    gain *= static_cast<float> (framesLeft / releaseFrames);
            }

            if (fadeRemaining >= 0)
            {
                if (fadeRemaining == 0)
                {
                    active = false;
                    return;
                }
                gain *= static_cast<float> (fadeRemaining) / static_cast<float> (kFadeFrames);
                --fadeRemaining;
            }

            const auto index = static_cast<int64_t> (position);
            const auto frac = static_cast<float> (position - static_cast<double> (index));

            // At a loop seam, interpolate towards the loop start instead of
            // past the loop end.
            int64_t next = index + 1;
            if (looping && static_cast<double> (next) >= region.loopEnd)
                next = static_cast<int64_t> (region.loopStart);
            const bool hasNext = next < sourceLength;
            const StereoGain mixGain = mix != nullptr ? mix->next() : StereoGain {};

            float frame[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* src = source[std::min (ch, sourceChannels - 1)];
                const float s0 = src[index];
                const float s1 = hasNext ? src[next] : 0.0f;
                frame[ch] = gain * (s0 + frac * (s1 - s0));
            }

            if (filter != nullptr)
                filter->process (frame[0], frame[1]);

            for (int ch = 0; ch < numOut && ch < 2; ++ch)
                if (out[ch] != nullptr)
                    out[ch][i] += (ch == 0 ? mixGain.left : mixGain.right) * frame[ch];

            position += step;
        }
    }

    static constexpr int kFadeFrames = 128;

private:
    double position = 0.0;
    double step = 1.0;
    float level = 1.0f;
    int fadeRemaining = -1;
    bool active = false;
    Envelope envelope;
};

} // namespace sampler
