#pragma once

#include "MidiMap.h"
#include "Timing.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace sampler
{

// Something that happens at an exact frame inside an audio block: a sequencer
// step, or a MIDI note played live.
struct StepEvent
{
    int offset = 0;         // frame within the block
    int track = 0;
    int step = 0;           // step index within the lane's pattern (-1 for a MIDI note)
    float velocity = 1.0f;
    bool noteOff = false;   // releases the track instead of triggering it
};

// Adds e to events, which stay sorted by offset. Events at the same offset
// keep the order they were added in. When events is full, e is dropped.
// Returns the new number of events.
inline int insertEvent (StepEvent* events, int count, int maxEvents, StepEvent e) noexcept
{
    if (count >= maxEvents)
        return count;

    int i = count;
    while (i > 0 && events[i - 1].offset > e.offset)
    {
        events[i] = events[i - 1];
        --i;
    }
    events[i] = e;
    return count + 1;
}

// Where a host (a DAW) is in its song at the start of an audio block.
// Beats are quarter notes from the start of the song.
struct HostPosition
{
    double beat = 0.0;
    double bpm = 120.0;
    bool playing = false;
    bool looping = false;              // the host repeats loopStart..loopEnd
    double loopStart = 0.0, loopEnd = 0.0;
};

// Lane patterns plus the musical clock. The UI writes patterns through the
// setters (atomics, safe from any thread); the audio thread calls advance()
// once per block.
//
// The clock runs in beats (quarter notes), not samples, so changing the BPM
// while playing keeps every lane in phase instead of jumping.
//
// Instead of its own clock it can follow a host's: call advanceWithHost()
// rather than advance(), and setBpm() and setPlaying() are not used.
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

    // Off: the clock keeps running but no steps play (for playing the tracks
    // from MIDI only).
    void setPatternOn (bool on) noexcept { patternOn.store (on); }
    bool isPatternOn() const noexcept { return patternOn.load(); }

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
        const int count = collectSteps ({ blockStart, blockEnd, blockStart, beatsPerFrame, 0, numFrames }, events, 0, maxEvents);

        framesSinceAnchor += numFrames;
        beatPosition.store (blockEnd);
        return count;
    }

    // Same, but at a host's song position. Lanes line up with beat 0 of the
    // song, so a step always falls at the same place in the song, wherever
    // playback started. Nothing plays before beat 0 (a count-in).
    int advanceWithHost (const HostPosition& host, double sampleRate, int numFrames, StepEvent* events, int maxEvents) noexcept
    {
        running.store (host.playing);

        if (! host.playing || numFrames <= 0 || sampleRate <= 0.0 || ! (host.bpm > 0.0))
        {
            hostContinues = false;
            return 0;
        }

        const double beatsPerFrame = host.bpm / 60.0 / sampleRate;

        // Look half a frame early, so a position that is a rounding error past
        // a step still plays it, and one just short of a loop end does not.
        const double early = 0.5 * beatsPerFrame;
        double from = host.beat - early;

        // Blocks that follow on from each other share an edge exactly, so
        // rounding or a tempo ramp never drops a step or plays it twice.
        if (hostContinues && host.beat > nextHostBeat - hostOverlap - kHostTolerance && host.beat < nextHostBeat + kHostTolerance)
            from = hostPlayedTo;

        const double beatEnd = host.beat + numFrames * beatsPerFrame;
        const bool wraps = host.looping && host.loopEnd - host.loopStart > numFrames * beatsPerFrame
                        && host.beat < host.loopEnd && beatEnd > host.loopEnd;
        int count = 0;

        if (wraps)
        {
            // The loop ends inside this block: play up to it, then from its start.
            const int seam = std::min (numFrames, static_cast<int> (std::ceil ((host.loopEnd - host.beat) / beatsPerFrame - 1.0e-6)));
            hostOverlap = beatEnd - host.loopEnd;
            nextHostBeat = host.loopStart + hostOverlap;
            hostPlayedTo = nextHostBeat - early;
            const double seamBeat = host.loopStart + (host.beat + seam * beatsPerFrame - host.loopEnd);
            count = collectSteps ({ from, host.loopEnd - early, host.beat, beatsPerFrame, 0, numFrames }, events, count, maxEvents);
            count = collectSteps ({ host.loopStart - early, hostPlayedTo, seamBeat, beatsPerFrame, seam, numFrames },
                                  events, count, maxEvents);
        }
        else
        {
            hostOverlap = 0.0;
            nextHostBeat = beatEnd;
            hostPlayedTo = std::max (beatEnd - early, from);
            count = collectSteps ({ from, hostPlayedTo, host.beat, beatsPerFrame, 0, numFrames }, events, count, maxEvents);
        }

        hostContinues = true;
        beatPosition.store (nextHostBeat);
        return count;
    }

private:
    // A stretch of beats to play inside a block.
    struct Span
    {
        double from, to;        // steps at from <= beat < to start here
        double frameBeat;       // the beat at firstFrame
        double beatsPerFrame;
        int firstFrame;
        int numFrames;          // of the whole block
    };

    int collectSteps (const Span& span, StepEvent* events, int count, int maxEvents) const noexcept
    {
        if (! patternOn.load())
            return count;

        for (int t = 0; t < kNumTracks; ++t)
        {
            const auto& lane = lanes[static_cast<std::size_t> (t)];
            const double sb = stepBeats (static_cast<NoteValue> (lane.noteValue.load()));
            const auto numSteps = static_cast<int64_t> (lane.numSteps.load());
            const uint32_t mask = lane.mask.load();
            if (lane.muted.load())
                continue;

            auto k = std::max<int64_t> (0, static_cast<int64_t> (std::ceil (span.from / sb)));
            while (k > 0 && static_cast<double> (k - 1) * sb >= span.from) --k;
            while (static_cast<double> (k) * sb < span.from) ++k;

            for (; static_cast<double> (k) * sb < span.to; ++k)
            {
                const int step = static_cast<int> (k % numSteps);
                if ((mask & (1u << static_cast<unsigned> (step))) == 0)
                    continue;

                // The small epsilon absorbs rounding in the accumulated beat
                // position, so a step due at frame 6000 lands on 6000, not 5999.
                const double frames = (static_cast<double> (k) * sb - span.frameBeat) / span.beatsPerFrame;
                const int offset = span.firstFrame + static_cast<int> (std::floor (frames + 1.0e-6));
                count = insertEvent (events, count, maxEvents, { std::clamp (offset, 0, span.numFrames - 1), t, step });
            }
        }
        return count;
    }

    double beatAt (int64_t frames) const noexcept
    {
        return anchorBeat + static_cast<double> (frames) * anchorBeatsPerFrame;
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
    std::atomic<bool> running { false }, resetRequested { false }, patternOn { true };
    std::atomic<double> beatPosition { 0.0 };
    // Audio thread only.
    double anchorBeat = 0.0;
    double anchorBeatsPerFrame = 0.0;
    int64_t framesSinceAnchor = 0;

    // Following a host (audio thread only). A block carries on from the last
    // one if it starts within the tolerance of where that one ended; anything
    // else is a jump. After a loop wrapped inside a block, a host may still
    // report the loop start next, up to hostOverlap beats back.
    static constexpr double kHostTolerance = 0.01; // beats
    bool hostContinues = false;
    double nextHostBeat = 0.0, hostPlayedTo = 0.0, hostOverlap = 0.0;
};

} // namespace sampler
