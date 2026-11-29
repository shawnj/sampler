#pragma once

#include "MidiMap.h"
#include "Timing.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace sampler
{

// A step that falls inside an audio block.
struct StepEvent
{
    int offset = 0;    // frame within the block
    int track = 0;
    int step = 0;      // step index within the lane's pattern
};

// Lane patterns plus the musical clock. The UI writes patterns through the
// setters (atomics, safe from any thread); the audio thread calls advance()
// once per block.
//
// The clock runs in beats (quarter notes), not samples, so changing the BPM
// while playing keeps every lane in phase instead of jumping.
class Sequencer
{
public:
    Sequencer()
    {
        for (auto& lane : lanes)
        {
            lane.mask.store (0);
            lane.numSteps.store (16);
            lane.noteValue.store (static_cast<int> (NoteValue::sixteenth));
            lane.muted.store (false);
        }
    }

    // --- Any thread ------------------------------------------------------

    void setPattern (int track, uint32_t stepMask, int numSteps, NoteValue nv) noexcept
    {
        auto& lane = lanes[static_cast<std::size_t> (track)];
        lane.mask.store (stepMask);
        lane.numSteps.store (clampSteps (numSteps));
        lane.noteValue.store (static_cast<int> (nv));
    }

    void setMuted (int track, bool muted) noexcept { lanes[static_cast<std::size_t> (track)].muted.store (muted); }
    void setBpm (double bpm) noexcept { tempo.store (clampBpm (bpm)); }
    void setPlaying (bool shouldPlay) noexcept
    {
        if (shouldPlay)
            resetRequested.store (true);
        running.store (shouldPlay);
    }

    bool isPlaying() const noexcept { return running.load(); }

    // Beats since Play, for the UI playheads.
    double getBeatPosition() const noexcept { return beatPosition.load(); }

    static double stepBeats (NoteValue nv) noexcept { return 4.0 / static_cast<double> (nv); }

    // Which step of a lane's pattern is playing at a beat position.
    int stepAt (int track, double beats) const noexcept
    {
        const auto& lane = lanes[static_cast<std::size_t> (track)];
        const auto n = static_cast<int64_t> (lane.numSteps.load());
        const auto k = static_cast<int64_t> (std::floor (beats / stepBeats (static_cast<NoteValue> (lane.noteValue.load()))));
        return static_cast<int> (((k % n) + n) % n);
    }

    // --- Audio thread ------------------------------------------------------

    // Finds the steps that start inside the next numFrames frames, writes up
    // to maxEvents of them (sorted by offset) into events, and advances the
    // clock. Returns the number of events written.
    //
    // A step at beat b fires in the block where blockStart <= b < blockEnd,
    // so a step on a block boundary fires exactly once.
    int advance (double sampleRate, int numFrames, StepEvent* events, int maxEvents) noexcept
    {
        if (resetRequested.exchange (false))
        {
            anchorBeat = 0.0;
            framesSinceAnchor = 0;
            anchorBeatsPerFrame = 0.0;
        }

        if (! running.load() || numFrames <= 0 || sampleRate <= 0.0)
            return 0;

        // Beat positions are computed from an integer frame count since the
        // last tempo change, so rounding never accumulates block by block.
        const double beatsPerFrame = tempo.load() / 60.0 / sampleRate;
        if (std::abs (beatsPerFrame - anchorBeatsPerFrame) > 1.0e-15)
        {
            anchorBeat = beatAt (framesSinceAnchor);
            framesSinceAnchor = 0;
            anchorBeatsPerFrame = beatsPerFrame;
        }

        const double blockStart = beatAt (framesSinceAnchor);
        const double blockEnd = beatAt (framesSinceAnchor + numFrames);
        int count = 0;

        for (int t = 0; t < kNumTracks; ++t)
        {
            const auto& lane = lanes[static_cast<std::size_t> (t)];
            const double sb = stepBeats (static_cast<NoteValue> (lane.noteValue.load()));
            const auto numSteps = static_cast<int64_t> (lane.numSteps.load());
            const uint32_t mask = lane.mask.load();
            const bool muted = lane.muted.load();

            auto k = static_cast<int64_t> (std::ceil (blockStart / sb));
            while (k > 0 && static_cast<double> (k - 1) * sb >= blockStart) --k;
            while (static_cast<double> (k) * sb < blockStart) ++k;

            for (; static_cast<double> (k) * sb < blockEnd; ++k)
            {
                const int step = static_cast<int> (k % numSteps);
                if (muted || (mask & (1u << static_cast<unsigned> (step))) == 0)
                    continue;

                // The small epsilon absorbs rounding in the accumulated beat
                // position, so a step due at frame 6000 lands on 6000, not 5999.
                int offset = static_cast<int> (std::floor ((static_cast<double> (k) * sb - blockStart) / beatsPerFrame + 1.0e-6));
                offset = offset < 0 ? 0 : (offset >= numFrames ? numFrames - 1 : offset);

                if (count < maxEvents)
                    insertSorted (events, count++, { offset, t, step });
            }
        }

        framesSinceAnchor += numFrames;
        beatPosition.store (blockEnd);
        return count;
    }

private:
    double beatAt (int64_t frames) const noexcept
    {
        return anchorBeat + static_cast<double> (frames) * anchorBeatsPerFrame;
    }

    static void insertSorted (StepEvent* events, int count, StepEvent e) noexcept
    {
        int i = count;
        while (i > 0 && events[i - 1].offset > e.offset)
        {
            events[i] = events[i - 1];
            --i;
        }
        events[i] = e;
    }

    struct Lane
    {
        std::atomic<uint32_t> mask;
        std::atomic<int> numSteps;
        std::atomic<int> noteValue;
        std::atomic<bool> muted;
    };

    std::array<Lane, kNumTracks> lanes;
    std::atomic<double> tempo { 120.0 };
    std::atomic<bool> running { false }, resetRequested { false };
    std::atomic<double> beatPosition { 0.0 };
    // Audio thread only.
    double anchorBeat = 0.0;
    double anchorBeatsPerFrame = 0.0;
    int64_t framesSinceAnchor = 0;
};

} // namespace sampler
