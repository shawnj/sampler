// Minimal self-contained tests for the engine core (no test framework needed).

#include "MidiMap.h"
#include "Timing.h"
#include "Sequencer.h"
#include "Voice.h"

#include <vector>

#include <cmath>
#include <cstdio>

using namespace sampler;

static int failures = 0;

#define CHECK(cond)                                                       \
    do                                                                    \
    {                                                                     \
        if (! (cond))                                                     \
        {                                                                 \
            std::printf ("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                   \
        }                                                                 \
    } while (false)

static bool near (double a, double b, double eps = 1e-6) { return std::abs (a - b) < eps; }

static void testStepLengths()
{
    // 120 BPM: quarter = 0.5 s, eighth = 0.25 s, sixteenth = 0.125 s.
    CHECK (near (stepLengthSeconds (120.0, NoteValue::quarter), 0.5));
    CHECK (near (stepLengthSeconds (120.0, NoteValue::eighth), 0.25));
    CHECK (near (stepLengthSeconds (120.0, NoteValue::sixteenth), 0.125));

    // 48 kHz at 120 BPM: a sixteenth is 6000 samples.
    CHECK (near (stepLengthSamples (120.0, NoteValue::sixteenth, 48000.0), 6000.0));

    // 44.1 kHz at 90 BPM: an eighth is 14700 samples.
    CHECK (near (stepLengthSamples (90.0, NoteValue::eighth, 44100.0), 14700.0));
}

static void testLanesStayAligned()
{
    // At an awkward tempo, a bar of 16ths, 8ths and 4ths must all end on
    // exactly the same sample, so lanes never drift apart.
    const double bpm = 133.0, sr = 44100.0;
    const auto bar16 = stepStartSample (16, bpm, NoteValue::sixteenth, sr);
    const auto bar8 = stepStartSample (8, bpm, NoteValue::eighth, sr);
    const auto bar4 = stepStartSample (4, bpm, NoteValue::quarter, sr);
    CHECK (bar16 == bar8);
    CHECK (bar8 == bar4);

    // 100 bars later they still agree.
    CHECK (stepStartSample (1600, bpm, NoteValue::sixteenth, sr) == stepStartSample (400, bpm, NoteValue::quarter, sr));
}

static void testClamps()
{
    CHECK (stepsPerBar (NoteValue::eighth) == 8);
    CHECK (clampSteps (0) == 1);
    CHECK (clampSteps (64) == 32);
    CHECK (clampSteps (12) == 12);
    CHECK (near (clampBpm (5.0), 20.0));
    CHECK (near (clampBpm (999.0), 300.0));
}

static void testMidiMap()
{
    MidiMap map;
    CHECK (map.trackForNote (36, 1) == 0);
    CHECK (map.trackForNote (39, 10) == 3);
    CHECK (map.trackForNote (40, 1) == -1);

    map.channel = 10;
    CHECK (map.trackForNote (36, 1) == -1);
    CHECK (map.trackForNote (36, 10) == 0);
}


// A ramp source where sample i has value i, so output values show exactly
// which source position was played.
struct RampSource
{
    explicit RampSource (int length) : data ((size_t) length)
    {
        for (int i = 0; i < length; ++i)
            data[(size_t) i] = (float) i;
        channels[0] = data.data();
    }
    std::vector<float> data;
    const float* channels[1] {};
};

static std::vector<float> renderMono (Voice& v, const RampSource& src, int frames, const Region& r)
{
    std::vector<float> l ((size_t) frames, 0.0f), rgt ((size_t) frames, 0.0f);
    float* out[2] { l.data(), rgt.data() };
    v.render (src.channels, 1, (int64_t) src.data.size(), out, 2, frames, r);
    return l;
}

static void testRegionNormalise()
{
    auto r = normaliseRegion ({ -10.0, 5000.0, 900.0, 100.0, true }, 1000.0);
    CHECK (near (r.start, 0.0));
    CHECK (near (r.end, 1000.0));
    CHECK (r.loopStart >= r.start && r.loopEnd <= r.end);
    CHECK (r.loopEnd - r.loopStart >= kMinRegionFrames);

    // End can never be before start.
    r = normaliseRegion ({ 500.0, 200.0, 0.0, 0.0, false }, 1000.0);
    CHECK (r.end - r.start >= kMinRegionFrames);
}

static void testOneShot()
{
    RampSource src (100);
    Region r { 10.0, 20.0, 10.0, 20.0, false };
    Voice v;
    v.trigger (r, 1.0, 1.0f);
    auto out = renderMono (v, src, 32, r);

    CHECK (near (out[0], 10.0));
    CHECK (near (out[9], 19.0));
    CHECK (near (out[10], 0.0)); // stopped at end
    CHECK (! v.isActive());
}

static void testLoop()
{
    RampSource src (100);
    // Play 10..30, then loop 20..30.
    Region r { 10.0, 40.0, 20.0, 30.0, true };
    Voice v;
    v.trigger (r, 1.0, 1.0f);
    auto out = renderMono (v, src, 40, r);

    CHECK (near (out[0], 10.0));
    CHECK (near (out[19], 29.0));
    CHECK (near (out[20], 20.0)); // wrapped to loop start
    CHECK (near (out[30], 20.0)); // and again
    CHECK (v.isActive());

    // Stop fades out instead of cutting.
    v.stop();
    auto tail = renderMono (v, src, Voice::kFadeFrames + 8, r);
    CHECK (tail[0] > 0.0f);
    CHECK (near (tail[(size_t) Voice::kFadeFrames + 4], 0.0));
    CHECK (! v.isActive());
}

static void testPlaybackRate()
{
    // A 48 kHz file on a 24 kHz device advances 2 source frames per output frame.
    RampSource src (100);
    Region r { 0.0, 100.0, 0.0, 100.0, false };
    Voice v;
    v.trigger (r, 2.0, 1.0f);
    auto out = renderMono (v, src, 4, r);
    CHECK (near (out[1], 2.0));
    CHECK (near (out[3], 6.0));

    // Half speed interpolates between frames.
    v.trigger (r, 0.5, 1.0f);
    out = renderMono (v, src, 4, r);
    CHECK (near (out[1], 0.5));
}

// Runs the sequencer for totalFrames in blocks of blockSize and returns the
// absolute frame of every event for one track.
static std::vector<int64_t> runSequencer (Sequencer& seq, int track, double sr, int64_t totalFrames, int blockSize)
{
    std::vector<int64_t> hits;
    StepEvent events[64];
    for (int64_t pos = 0; pos < totalFrames; pos += blockSize)
    {
        const int n = seq.advance (sr, blockSize, events, 64);
        for (int i = 0; i < n; ++i)
            if (events[i].track == track)
                hits.push_back (pos + events[i].offset);
    }
    return hits;
}

static void testSequencerTiming()
{
    // 120 BPM at 48 kHz: 16ths every 6000 frames. All 16 steps on.
    Sequencer seq;
    seq.setPattern (0, 0xFFFFu, 16, NoteValue::sixteenth);
    seq.setBpm (120.0);
    seq.setPlaying (true);

    auto hits = runSequencer (seq, 0, 48000.0, 48000, 500); // exactly one second
    CHECK (hits.size() == 8);
    for (size_t i = 0; i < hits.size(); ++i)
        CHECK (hits[i] == (int64_t) i * 6000);
}

static void testSequencerBlockSizeIndependent()
{
    // The same pattern gives the same hits whatever the block size, so a
    // step on a block boundary is neither doubled nor dropped.
    Sequencer s1, s2;
    for (auto* s : { &s1, &s2 })
    {
        s->setPattern (1, 0b1011u, 4, NoteValue::eighth);
        s->setBpm (133.0);
        s->setPlaying (true);
    }
    auto h1 = runSequencer (s1, 1, 44100.0, 44100 * 4, 64);
    auto h2 = runSequencer (s2, 1, 44100.0, 44100 * 4, 1000);
    CHECK (h1.size() == h2.size());
    for (size_t i = 0; i < h1.size() && i < h2.size(); ++i)
        CHECK (std::abs (h1[i] - h2[i]) <= 1);
}

static void testSequencerPolymeter()
{
    // 4ths lane with 4 steps and 16ths lane with 16 steps line up on every bar.
    Sequencer seq;
    seq.setPattern (0, 0x1u, 4, NoteValue::quarter);      // step 1 only
    seq.setPattern (1, 0x1u, 16, NoteValue::sixteenth);   // step 1 only
    seq.setBpm (100.0);
    seq.setPlaying (true);

    StepEvent events[64];
    std::vector<int64_t> a, b;
    for (int64_t pos = 0; pos < 44100 * 10; pos += 256)
    {
        const int n = seq.advance (44100.0, 256, events, 64);
        for (int i = 0; i < n; ++i)
            (events[i].track == 0 ? a : b).push_back (pos + events[i].offset);
    }
    CHECK (! a.empty());
    CHECK (a == b);

    // Step lookup for the playheads.
    CHECK (seq.stepAt (0, 0.0) == 0);
    CHECK (seq.stepAt (0, 5.5) == 1);  // beat 5.5 -> 6th quarter -> step 1 of 4
    CHECK (seq.stepAt (1, 1.25) == 5);
}

static void testSequencerMuteAndStop()
{
    Sequencer seq;
    seq.setPattern (2, 0xFFFFFFFFu, 32, NoteValue::sixteenth);
    seq.setBpm (120.0);
    seq.setPlaying (true);
    seq.setMuted (2, true);
    CHECK (runSequencer (seq, 2, 48000.0, 48000, 512).empty());

    seq.setMuted (2, false);
    seq.setPlaying (false);
    CHECK (runSequencer (seq, 2, 48000.0, 48000, 512).empty());

    // Restarting resets to step 1 at frame 0.
    seq.setPlaying (true);
    auto hits = runSequencer (seq, 2, 48000.0, 6000, 500);
    CHECK (! hits.empty() && hits[0] == 0);
}

int main()
{
    testStepLengths();
    testLanesStayAligned();
    testClamps();
    testMidiMap();
    testRegionNormalise();
    testOneShot();
    testLoop();
    testPlaybackRate();
    testSequencerTiming();
    testSequencerBlockSizeIndependent();
    testSequencerPolymeter();
    testSequencerMuteAndStop();

    if (failures == 0)
        std::printf ("All core tests passed\n");

    return failures == 0 ? 0 : 1;
}
