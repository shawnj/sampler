#pragma once

#include "Voice.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sampler
{

// Stretch to BPM: a track's sample is told how many beats it lasts, and is
// then time-stretched (pitch kept) so that those beats fit the project tempo.
//
// The span that lasts `beats` is the loop (Loop Start to Loop End) in loop
// mode, and Start to End in one-shot mode, so a trimmed loop repeats exactly
// on the beat.

constexpr double kMinStretchBeats = 0.25;
constexpr double kMaxStretchBeats = 64.0;

// Output length / input length. Beyond this the stretch smears badly, so it is
// held at the limit (the UI says so).
constexpr double kMinStretchFactor = 0.25;
constexpr double kMaxStretchFactor = 4.0;

inline double clampStretchBeats (double beats) noexcept
{
    if (! std::isfinite (beats))
        return 4.0;
    return std::clamp (beats, kMinStretchBeats, kMaxStretchBeats);
}

// Frames of the span that must last `beats`.
inline double stretchSpanFrames (const Region& r) noexcept
{
    return r.loop ? r.loopEnd - r.loopStart : r.end - r.start;
}

// The tempo the sample is at now, if the span lasts `beats`.
inline double originalBpm (double spanFrames, double sampleRate, double beats) noexcept
{
    if (spanFrames <= 0.0 || sampleRate <= 0.0)
        return 0.0;
    return beats * 60.0 * sampleRate / spanFrames;
}

// How much longer the stretched audio is than the original, so the span lasts
// `beats` at `bpm`. Playback still resamples by pitchRatio (the pitch knobs),
// which shortens it again by that much, so it is stretched by pitchRatio more.
inline double stretchFactor (double spanFrames, double sampleRate, double beats, double bpm,
                             double pitchRatio = 1.0) noexcept
{
    if (spanFrames <= 0.0 || sampleRate <= 0.0 || bpm <= 0.0 || pitchRatio <= 0.0)
        return 1.0;
    const double targetSeconds = clampStretchBeats (beats) * 60.0 / bpm;
    const double factor = targetSeconds / (spanFrames / sampleRate) * pitchRatio;
    return std::clamp (factor, kMinStretchFactor, kMaxStretchFactor);
}

// A first guess at how many beats the span lasts: the power of two
// (1/4 beat .. 64 beats) whose original tempo is closest to the project's, so
// a 2-second loop at 120 BPM guesses 4 beats and at 70 BPM guesses 2.
inline double guessStretchBeats (double spanFrames, double sampleRate, double bpm) noexcept
{
    if (spanFrames <= 0.0 || sampleRate <= 0.0 || bpm <= 0.0)
        return 4.0;

    double best = 4.0, bestDistance = 1e9;
    for (double beats = kMinStretchBeats; beats <= kMaxStretchBeats; beats *= 2.0)
    {
        const double distance = std::abs (std::log2 (originalBpm (spanFrames, sampleRate, beats) / bpm));
        if (distance < bestDistance - 1e-9)
        {
            best = beats;
            bestDistance = distance;
        }
    }
    return best;
}

// Time-stretches frames [from, from + count) of each input channel by factor
// (output length = round (count * factor)), keeping the pitch. Not real-time
// safe: it allocates, so run it off the audio thread.
inline std::vector<std::vector<float>> timeStretch (const float* const* input, int numChannels,
                                                    int64_t from, int64_t count, double factor,
                                                    double sampleRate)
{
    std::vector<std::vector<float>> out;
    if (input == nullptr || numChannels <= 0 || count <= 0 || factor <= 0.0 || sampleRate <= 0.0)
        return out;

    const auto outCount = std::max<int64_t> (1, std::llround ((double) count * factor));

    // The stretcher needs some input to work with: pad very short spans with
    // silence (and stretch the padding too), then cut the result back.
    signalsmith::stretch::SignalsmithStretch<float> stretcher (0x5eed);
    stretcher.presetDefault (numChannels, (float) sampleRate);
    const auto minInput = (int64_t) stretcher.outputSeekLength ((float) (1.0 / factor)) + 1;
    const auto paddedIn = std::max (count, minInput);
    const auto paddedOut = std::max<int64_t> (outCount, std::llround ((double) paddedIn * factor));

    std::vector<std::vector<float>> in ((size_t) numChannels, std::vector<float> ((size_t) paddedIn, 0.0f));
    for (int ch = 0; ch < numChannels; ++ch)
        std::copy (input[ch] + from, input[ch] + from + count, in[(size_t) ch].begin());

    out.assign ((size_t) numChannels, std::vector<float> ((size_t) paddedOut, 0.0f));

    std::vector<float*> inPtrs, outPtrs;
    for (auto& v : in)
        inPtrs.push_back (v.data());
    for (auto& v : out)
        outPtrs.push_back (v.data());

    stretcher.exact (inPtrs.data(), (int) paddedIn, outPtrs.data(), (int) paddedOut);

    for (auto& v : out)
        v.resize ((size_t) outCount);
    return out;
}

} // namespace sampler
