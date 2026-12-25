// Minimal self-contained tests for the engine core (no test framework needed).

#include "Envelope.h"
#include "MidiMap.h"
#include "PatternBars.h"
#include "PatternLength.h"
#include "Mixer.h"
#include "Timing.h"
#include "Sequencer.h"
#include "TimeStretch.h"
#include "TrackFx.h"
#include "Voice.h"

#include <vector>

#include <algorithm>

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

static void testPatternCycle()
{
    CHECK (laneSixteenths (16, NoteValue::sixteenth) == 16);
    CHECK (laneSixteenths (3, NoteValue::quarter) == 12);
    CHECK (laneSixteenths (5, NoteValue::eighth) == 10);
    CHECK (laneSixteenths (0, NoteValue::eighth) == 2); // clamped to one step

    // 16 sixteenths against 3 quarters: back in line after 48 sixteenths (3 bars).
    std::vector<LaneLength> lanes { { 16, NoteValue::sixteenth, true }, { 3, NoteValue::quarter, true } };
    CHECK (patternCycle (lanes).sixteenths == 48);
    CHECK (! patternCycle (lanes).capped);

    // Lanes that do not count are ignored.
    lanes.push_back ({ 7, NoteValue::sixteenth, false });
    CHECK (patternCycle (lanes).sixteenths == 48);

    // A single short lane is its own cycle, even under a bar.
    CHECK (patternCycle (std::vector<LaneLength> { { 6, NoteValue::sixteenth, true } }).sixteenths == 6);

    // Nothing counts: one bar.
    CHECK (patternCycle (std::vector<LaneLength> {}).sixteenths == 16);
    CHECK (patternCycle (std::vector<LaneLength> { { 5, NoteValue::eighth, false } }).sixteenths == 16);

    // Coprime lengths run past the limit and are capped at 64 bars.
    std::vector<LaneLength> wild { { 31, NoteValue::sixteenth, true }, { 29, NoteValue::sixteenth, true },
                                   { 27, NoteValue::sixteenth, true } };
    CHECK (patternCycle (wild).sixteenths == kMaxExportSixteenths);
    CHECK (patternCycle (wild).capped);

    CHECK (clampExportBars (0) == 1);
    CHECK (clampExportBars (65) == 64);

    // 1 bar at 120 BPM is 2 s; frames line up with the sequencer grid.
    CHECK (sixteenthsToFrames (16, 120.0, 48000.0) == 96000);
    CHECK (sixteenthsToFrames (48, 133.0, 44100.0) == stepStartSample (12, 133.0, NoteValue::quarter, 44100.0));
}

static void testMidiMap()
{
    MidiMap map;
    CHECK (map.trackForNote (36, 1) == 0);
    CHECK (map.trackForNote (39, 10) == 3);
    CHECK (map.trackForNote (40, 1) == 4);
    CHECK (map.trackForNote (41, 1) == 5);
    CHECK (map.trackForNote (42, 1) == -1);
    CHECK (map.trackForNote (35, 1) == -1);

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

static void testVolumeAndPanLaws()
{
    CHECK (near (dbToGain (0.0f), 1.0, 1e-6));
    CHECK (near (dbToGain (-6.0f), 0.501187, 1e-5));
    CHECK (near (dbToGain (6.0f), 1.995262, 1e-5));
    CHECK (dbToGain (kMinVolumeDb) == 0.0f);   // bottom of the range is silence
    CHECK (dbToGain (-200.0f) == 0.0f);
    CHECK (near (dbToGain (99.0f), dbToGain (kMaxVolumeDb), 1e-6)); // clamped
    CHECK (near (clampVolumeDb (NAN), kDefaultVolumeDb));
    CHECK (near (clampPan (-5.0f), -1.0));
    CHECK (near (clampPan (NAN), 0.0));

    // Centre is unity on both sides, so old projects sound the same.
    auto c = panGains (0.0f);
    CHECK (near (c.left, 1.0, 1e-5) && near (c.right, 1.0, 1e-5));

    // Hard left / right silence the other side.
    auto l = panGains (-1.0f);
    CHECK (near (l.right, 0.0, 1e-5) && near (l.left, std::sqrt (2.0), 1e-5));
    auto r = panGains (1.0f);
    CHECK (near (r.left, 0.0, 1e-5) && near (r.right, std::sqrt (2.0), 1e-5));

    // Constant power across the whole sweep.
    for (int i = -10; i <= 10; ++i)
    {
        const auto g = panGains ((float) i / 10.0f);
        CHECK (near (g.left * g.left + g.right * g.right, 2.0, 1e-4));
    }

    const auto t = trackGains (-6.0f, 0.0f);
    CHECK (near (t.left, 0.501187, 1e-5) && near (t.right, 0.501187, 1e-5));
}

static void testGainRampIsSmooth()
{
    GainRamp ramp;
    ramp.prepare (48000.0, 0.01); // 480 frames
    CHECK (near (ramp.next().left, 1.0));

    ramp.setTarget ({ 0.0f, 2.0f });
    float prevL = 1.0f, prevR = 1.0f;
    float maxJump = 0.0f;
    for (int i = 0; i < 480; ++i)
    {
        const auto g = ramp.next();
        maxJump = std::max ({ maxJump, std::abs (g.left - prevL), std::abs (g.right - prevR) });
        prevL = g.left;
        prevR = g.right;
    }
    // No zipper: each frame moves by about 1/480 of the change.
    CHECK (maxJump < 0.003f);
    CHECK (! ramp.isRamping());
    CHECK (near (prevL, 0.0) && near (prevR, 2.0)); // lands exactly on target

    // Retargeting mid-ramp continues from where it is, without a jump.
    ramp.setTarget ({ 1.0f, 1.0f });
    for (int i = 0; i < 100; ++i)
        ramp.next();
    const auto mid = ramp.getCurrent();
    ramp.setTarget ({ 0.0f, 0.0f });
    const auto after = ramp.next();
    CHECK (std::abs (after.left - mid.left) < 0.01f);

    ramp.snap();
    CHECK (near (ramp.next().left, 0.0));
}

static void testVoiceAppliesMix()
{
    RampSource src (100);
    Region r { 10.0, 90.0, 10.0, 90.0, false };

    GainRamp mix;
    mix.prepare (48000.0);
    mix.setTarget (trackGains (-6.0f, -1.0f)); // -6 dB, hard left
    mix.snap();

    Voice v;
    v.trigger (r, 1.0, 1.0f);
    std::vector<float> l (8, 0.0f), rgt (8, 0.0f);
    float* out[2] { l.data(), rgt.data() };
    v.render (src.channels, 1, (int64_t) src.data.size(), out, 2, 8, r, &mix);

    const double g = 0.501187 * std::sqrt (2.0);
    CHECK (near (l[0], 10.0 * g, 1e-3));
    CHECK (near (l[5], 15.0 * g, 1e-3));
    CHECK (near (rgt[0], 0.0) && near (rgt[5], 0.0));

    // Without a mix the voice plays at unity, as before.
    Voice plain;
    plain.trigger (r, 1.0, 1.0f);
    std::vector<float> l2 (4, 0.0f), r2 (4, 0.0f);
    float* out2[2] { l2.data(), r2.data() };
    plain.render (src.channels, 1, (int64_t) src.data.size(), out2, 2, 4, r);
    CHECK (near (l2[0], 10.0) && near (r2[0], 10.0));
}

static void testPitchMath()
{
    CHECK (near (pitchRatio (0.0f, 0.0f), 1.0));
    CHECK (near (pitchRatio (12.0f, 0.0f), 2.0));
    CHECK (near (pitchRatio (-12.0f, 0.0f), 0.5));
    CHECK (near (pitchRatio (24.0f, 0.0f), 4.0));
    CHECK (near (pitchRatio (7.0f, 0.0f), 1.4983070769, 1e-9));
    CHECK (near (pitchRatio (0.0f, 100.0f), pitchRatio (1.0f, 0.0f)));
    CHECK (near (pitchRatio (0.0f, -50.0f), std::pow (2.0, -0.5 / 12.0)));

    // Clamps: whole semitones within +-24, cents within +-100, junk -> 0.
    CHECK (near (clampSemitones (30.0f), 24.0));
    CHECK (near (clampSemitones (-30.0f), -24.0));
    CHECK (near (clampSemitones (2.4f), 2.0));
    CHECK (near (clampSemitones (NAN), 0.0));
    CHECK (near (clampCents (250.0f), 100.0));
    CHECK (near (clampCents (INFINITY), 0.0));
    CHECK (near (pitchRatio (100.0f, 1000.0f), pitchRatio (24.0f, 100.0f)));
}

static void testVoicePitchChangeWhilePlaying()
{
    RampSource src (200);
    Region r { 0.0, 200.0, 0.0, 200.0, false };
    Voice v;
    v.trigger (r, 1.0, 1.0f);
    auto out = renderMono (v, src, 4, r); // reads 0,1,2,3
    CHECK (near (out[3], 3.0));

    // An octave up: carries on from frame 4 at 2 frames per output frame.
    v.setIncrement (2.0);
    out = renderMono (v, src, 3, r);
    CHECK (near (out[0], 4.0));
    CHECK (near (out[1], 6.0));
    CHECK (near (out[2], 8.0));

    // Bad increments are ignored.
    v.setIncrement (0.0);
    out = renderMono (v, src, 1, r);
    CHECK (near (out[0], 10.0));
}

static void testFilterClamps()
{
    CHECK (near (clampCutoff (5.0f), kMinCutoffHz));
    CHECK (near (clampCutoff (1.0e6f), kMaxCutoffHz));
    CHECK (near (clampCutoff (NAN), kDefaultCutoffHz));
    CHECK (near (clampResonance (-1.0f), 0.0));
    CHECK (near (clampResonance (3.0f), 1.0));
    CHECK (toFilterType (2) == FilterType::highPass);
    CHECK (toFilterType (9) == FilterType::off);
    CHECK (toFilterType (-1) == FilterType::off);
    CHECK (near (resonanceToQ (0.0f), 0.70710678, 1e-6));
    CHECK (near (resonanceToQ (1.0f), 20.0, 1e-6));
}

// RMS of the filter's response to a sine, after letting it settle.
static double sineRms (FilterType type, float cutoff, float res, double freq, double sr = 48000.0)
{
    TrackFilter f;
    f.setParameters (type, cutoff, res);
    f.prepare (sr);

    const int settle = 4800, measure = 9600;
    double sum = 0.0;
    for (int i = 0; i < settle + measure; ++i)
    {
        float l = (float) std::sin (2.0 * 3.14159265358979 * freq * i / sr), r = l;
        f.process (l, r);
        if (i >= settle)
            sum += (double) l * l;
    }
    return std::sqrt (sum / measure) * std::sqrt (2.0); // 1.0 = unity gain
}

static void testFilterResponses()
{
    // Off passes the signal untouched.
    CHECK (near (sineRms (FilterType::off, 100.0f, 1.0f, 5000.0), 1.0, 1e-3));

    // Low-pass at 1 kHz: lows pass, highs are cut (12 dB/octave).
    CHECK (near (sineRms (FilterType::lowPass, 1000.0f, 0.0f, 100.0), 1.0, 0.02));
    CHECK (sineRms (FilterType::lowPass, 1000.0f, 0.0f, 8000.0) < 0.03);
    CHECK (near (sineRms (FilterType::lowPass, 1000.0f, 0.0f, 1000.0), 0.7071, 0.03)); // -3 dB at cutoff

    // High-pass at 1 kHz: the opposite.
    CHECK (sineRms (FilterType::highPass, 1000.0f, 0.0f, 100.0) < 0.03);
    CHECK (near (sineRms (FilterType::highPass, 1000.0f, 0.0f, 10000.0), 1.0, 0.02));

    // Band-pass: peaks at the cutoff, cuts both sides.
    const double peak = sineRms (FilterType::bandPass, 1000.0f, 0.5f, 1000.0);
    CHECK (near (peak, 1.0, 0.05));
    CHECK (sineRms (FilterType::bandPass, 1000.0f, 0.5f, 100.0) < 0.2 * peak);
    CHECK (sineRms (FilterType::bandPass, 1000.0f, 0.5f, 10000.0) < 0.2 * peak);

    // Resonance boosts the low-pass at its cutoff.
    CHECK (sineRms (FilterType::lowPass, 1000.0f, 0.8f, 1000.0) > 3.0);

    // Cutoff above Nyquist at a low device rate stays stable.
    const double high = sineRms (FilterType::lowPass, 20000.0f, 1.0f, 1000.0, 22050.0);
    CHECK (std::isfinite (high) && high < 2.0);
}

static void testFilterSmoothing()
{
    const double sr = 48000.0;
    TrackFilter f;
    f.setParameters (FilterType::lowPass, 200.0f, 0.0f);
    f.prepare (sr);
    CHECK (near (f.getCurrentCutoff(), 200.0, 1e-6));

    // Jump the cutoff target: the actual cutoff glides there, it does not jump.
    f.setParameters (FilterType::lowPass, 12800.0f, 0.0f);
    CHECK (f.isGliding());
    float maxStep = 0.0f, prev = 0.0f;
    for (int i = 0; i < 4800; ++i)
    {
        float l = (float) std::sin (2.0 * 3.14159265358979 * 440.0 * i / sr), r = l;
        f.process (l, r);
        if (i == 0)
            CHECK (f.getCurrentCutoff() < 400.0); // one frame in, still near the start
        if (i > 0)
            maxStep = std::max (maxStep, std::abs (l - prev));
        prev = l;
    }
    // A 440 Hz sine at 48 kHz moves at most ~0.058 per frame; no clicks on top.
    CHECK (maxStep < 0.08f);
    CHECK (near (std::log2 (f.getCurrentCutoff()), std::log2 (12800.0), 0.1));

    // snap() jumps straight to the target.
    f.setParameters (FilterType::lowPass, 500.0f, 0.0f);
    f.snap();
    CHECK (near (f.getCurrentCutoff(), 500.0, 1e-6));
    CHECK (! f.isGliding());
}

static void testFilterTypeCrossfade()
{
    // Switching Off -> High-pass on a DC signal fades out over ~20 ms instead
    // of dropping to zero in one frame.
    const double sr = 48000.0;
    TrackFilter f;
    f.prepare (sr);
    for (int i = 0; i < 100; ++i)
    {
        float l = 1.0f, r = 1.0f;
        f.process (l, r);
        CHECK (near (l, 1.0));
    }

    f.setParameters (FilterType::highPass, 1000.0f, 0.0f);
    float prev = 1.0f, maxStep = 0.0f, last = 1.0f;
    for (int i = 0; i < 4800; ++i)
    {
        float l = 1.0f, r = 1.0f;
        f.process (l, r);
        maxStep = std::max (maxStep, std::abs (l - prev));
        prev = last = l;
    }
    CHECK (maxStep < 0.05f);
    CHECK (std::abs (last) < 1.0e-3f);
    CHECK (f.getType() == FilterType::highPass);
}

static void testVoiceAppliesFilter()
{
    // A constant (DC) sample through a high-pass dies away; through a low-pass it stays.
    std::vector<float> dc (48000, 0.5f);
    const float* channels[1] { dc.data() };
    Region r { 0.0, 48000.0, 0.0, 48000.0, false };

    auto renderWith = [&] (FilterType type)
    {
        TrackFilter filter;
        filter.setParameters (type, 1000.0f, 0.0f);
        filter.prepare (48000.0);
        Voice v;
        v.trigger (r, 1.0, 1.0f);
        std::vector<float> l (4800, 0.0f), rgt (4800, 0.0f);
        float* out[2] { l.data(), rgt.data() };
        v.render (channels, 1, (int64_t) dc.size(), out, 2, 4800, r, nullptr, &filter);
        return l.back();
    };

    CHECK (near (renderWith (FilterType::lowPass), 0.5, 1e-3));
    CHECK (std::abs (renderWith (FilterType::highPass)) < 1e-3);
    CHECK (near (renderWith (FilterType::off), 0.5, 1e-6));
}

static void testPatternBars()
{
    // Steps for 1 and 2 bars at each note value.
    CHECK (stepsForBars (1, NoteValue::sixteenth) == 16);
    CHECK (stepsForBars (2, NoteValue::sixteenth) == 32);
    CHECK (stepsForBars (1, NoteValue::eighth) == 8);
    CHECK (stepsForBars (2, NoteValue::eighth) == 16);
    CHECK (stepsForBars (1, NoteValue::quarter) == 4);
    CHECK (stepsForBars (2, NoteValue::quarter) == 8);
    CHECK (stepsForBars (0, NoteValue::eighth) == 8);   // clamped to 1 bar
    CHECK (stepsForBars (9, NoteValue::eighth) == 16);  // clamped to 2 bars

    // The bar count follows from the step count; anything else is custom.
    CHECK (barsForSteps (16, NoteValue::sixteenth) == 1);
    CHECK (barsForSteps (32, NoteValue::sixteenth) == 2);
    CHECK (barsForSteps (16, NoteValue::eighth) == 2);
    CHECK (barsForSteps (8, NoteValue::quarter) == 2);
    CHECK (barsForSteps (5, NoteValue::eighth) == kCustomBars);
    CHECK (barsForSteps (24, NoteValue::sixteenth) == kCustomBars);
    CHECK (barsForSteps (12, NoteValue::quarter) == kCustomBars);

    // 1 -> 2 bars copies bar 1 into bar 2.
    {
        const auto p = setLaneBars (16, 0x1111u, NoteValue::sixteenth, 2);
        CHECK (p.numSteps == 32);
        CHECK (p.stepMask == 0x11111111u);
    }
    {
        const auto p = setLaneBars (8, 0x81u, NoteValue::eighth, 2);
        CHECK (p.numSteps == 16);
        CHECK (p.stepMask == 0x8181u);
    }
    {
        const auto p = setLaneBars (4, 0x5u, NoteValue::quarter, 2);
        CHECK (p.numSteps == 8);
        CHECK (p.stepMask == 0x55u);
    }

    // 2 -> 1 bar keeps bar 1 and drops bar 2.
    {
        const auto p = setLaneBars (32, 0xf0000101u, NoteValue::sixteenth, 1);
        CHECK (p.numSteps == 16);
        CHECK (p.stepMask == 0x0101u);
    }
    {
        const auto p = setLaneBars (16, 0xff03u, NoteValue::eighth, 1);
        CHECK (p.numSteps == 8);
        CHECK (p.stepMask == 0x03u);
    }

    // Same length: nothing changes.
    {
        const auto p = setLaneBars (32, 0x80000001u, NoteValue::sixteenth, 2);
        CHECK (p.numSteps == 32);
        CHECK (p.stepMask == 0x80000001u);
    }

    // From a custom length: steps that fit stay, new ones start empty.
    {
        const auto p = setLaneBars (5, 0x1fu, NoteValue::eighth, 2);
        CHECK (p.numSteps == 16);
        CHECK (p.stepMask == 0x1fu);
    }
    {
        const auto p = setLaneBars (24, 0xffffffu, NoteValue::sixteenth, 1);
        CHECK (p.numSteps == 16);
        CHECK (p.stepMask == 0xffffu);
    }

    // Stray bits above the step count are ignored, not copied into bar 2.
    {
        const auto p = setLaneBars (16, 0xffff0001u, NoteValue::sixteenth, 2);
        CHECK (p.stepMask == 0x00010001u);
    }

    // A 2-bar lane plays bar 2 and then wraps back to bar 1.
    {
        Sequencer seq;
        const auto p = setLaneBars (16, 0x1u, NoteValue::sixteenth, 2);
        seq.setPattern (0, p.stepMask, p.numSteps, NoteValue::sixteenth);
        CHECK (seq.stepAt (0, 4.0) == 16);  // beat 4 = first step of bar 2
        CHECK (seq.stepAt (0, 8.0) == 0);   // beat 8 = back to bar 1

        // 120 BPM at 48 kHz: one bar = 2 s = 96000 frames. Over 4 bars the
        // kick on step 0 of each bar fires 4 times.
        seq.setBpm (120.0);
        seq.setPlaying (true);
        int hits = 0;
        StepEvent events[64];
        for (int block = 0; block < 4 * 96000 / 512; ++block)
        {
            const int n = seq.advance (48000.0, 512, events, 64);
            for (int i = 0; i < n; ++i)
                hits += events[i].track == 0 ? 1 : 0;
        }
        CHECK (hits == 4);
    }

    // A 2-bar lane doubles the export cycle.
    {
        const std::vector<LaneLength> lanes { { 32, NoteValue::sixteenth, true }, { 8, NoteValue::eighth, true } };
        CHECK (patternCycle (lanes).sixteenths == 32);
    }
}

static void testStretchMath()
{
    // A 2-second loop at 48 kHz that lasts 4 beats is at 120 BPM.
    const double sr = 48000.0, span = 2.0 * sr;
    CHECK (near (originalBpm (span, sr, 4.0), 120.0));

    // At 120 BPM it plays as is; at 60 BPM it lasts twice as long; at 240, half.
    CHECK (near (stretchFactor (span, sr, 4.0, 120.0), 1.0));
    CHECK (near (stretchFactor (span, sr, 4.0, 60.0), 2.0));
    CHECK (near (stretchFactor (span, sr, 4.0, 240.0), 0.5));

    // Pitching up an octave plays twice as fast, so it is stretched twice as much.
    CHECK (near (stretchFactor (span, sr, 4.0, 120.0, 2.0), 2.0));

    // Held at the limits.
    CHECK (near (stretchFactor (span, sr, 64.0, 20.0), kMaxStretchFactor));
    CHECK (near (stretchFactor (span, sr, 0.25, 300.0), kMinStretchFactor));

    // Nonsense in, no stretch out.
    CHECK (near (stretchFactor (0.0, sr, 4.0, 120.0), 1.0));

    // The span is the loop in loop mode, Start to End otherwise.
    Region r { 100.0, 1100.0, 300.0, 800.0, false };
    CHECK (near (stretchSpanFrames (r), 1000.0));
    r.loop = true;
    CHECK (near (stretchSpanFrames (r), 500.0));

    CHECK (near (clampStretchBeats (0.0), kMinStretchBeats));
    CHECK (near (clampStretchBeats (1000.0), kMaxStretchBeats));
}

static void testStretchGuess()
{
    const double sr = 44100.0;
    // 2 s at 120 BPM: 4 beats. At 70 BPM: 2 beats (60 BPM) beats 4 (120).
    CHECK (near (guessStretchBeats (2.0 * sr, sr, 120.0), 4.0));
    CHECK (near (guessStretchBeats (2.0 * sr, sr, 70.0), 2.0));
    // A 92 BPM one-bar loop guessed at a 100 BPM project: 4 beats.
    CHECK (near (guessStretchBeats (4.0 * 60.0 / 92.0 * sr, sr, 100.0), 4.0));
    // A two-bar loop at 128 BPM in a 128 BPM project: 8 beats.
    CHECK (near (guessStretchBeats (8.0 * 60.0 / 128.0 * sr, sr, 128.0), 8.0));
}

// Rising zero crossings per second, to measure pitch.
static double frequencyOf (const std::vector<float>& x, double sr, size_t from, size_t to)
{
    int crossings = 0;
    for (size_t i = from + 1; i < to; ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f)
            ++crossings;
    return crossings * sr / (double) (to - from);
}

static double rms (const std::vector<float>& x, size_t from, size_t to)
{
    double sum = 0.0;
    for (size_t i = from; i < to; ++i)
        sum += (double) x[i] * x[i];
    return std::sqrt (sum / (double) (to - from));
}

static void testTimeStretchKeepsPitch()
{
    const double sr = 48000.0, hz = 440.0;
    const int length = 48000; // 1 s
    std::vector<float> left ((size_t) length), right ((size_t) length);
    for (int i = 0; i < length; ++i)
    {
        left[(size_t) i] = 0.5f * (float) std::sin (2.0 * M_PI * hz * i / sr);
        right[(size_t) i] = 0.25f * (float) std::sin (2.0 * M_PI * hz * i / sr);
    }
    const float* in[] { left.data(), right.data() };

    for (double factor : { 0.75, 1.5, 2.0 })
    {
        const auto out = timeStretch (in, 2, 0, length, factor, sr);
        CHECK (out.size() == 2);
        const auto expected = (size_t) std::llround (length * factor);
        CHECK (out[0].size() == expected && out[1].size() == expected);

        // Same pitch and level in the middle, whatever the length.
        const size_t a = expected / 4, b = expected * 3 / 4;
        CHECK (std::abs (frequencyOf (out[0], sr, a, b) - hz) < 5.0);
        CHECK (std::abs (rms (out[0], a, b) - 0.5 / std::sqrt (2.0)) < 0.06);
        CHECK (std::abs (rms (out[1], a, b) - 0.25 / std::sqrt (2.0)) < 0.03);
    }

    // Part of the input only, and a span shorter than the stretcher's window.
    const auto part = timeStretch (in, 1, 1000, 2000, 1.5, sr);
    CHECK (part.size() == 1 && part[0].size() == 3000);
    const auto tiny = timeStretch (in, 1, 0, 64, 2.0, sr);
    CHECK (tiny.size() == 1 && tiny[0].size() == 128);

    CHECK (timeStretch (in, 2, 0, 0, 1.5, sr).empty());
}

static void testMuteAndSolo()
{
    // No solo anywhere: only mute matters.
    CHECK (isTrackAudible (false, false, false));
    CHECK (! isTrackAudible (true, false, false));
    // A solo somewhere: only soloed tracks are heard.
    CHECK (isTrackAudible (false, true, true));
    CHECK (! isTrackAudible (false, false, true));
    // Mute wins over solo.
    CHECK (! isTrackAudible (true, true, true));
}

// Constant 1.0 source, so the output is the gain applied.
struct OnesSource
{
    explicit OnesSource (int length) : data ((size_t) length, 1.0f) { channels[0] = data.data(); }
    std::vector<float> data;
    const float* channels[1] {};
};

static std::vector<float> renderOnes (Voice& v, const OnesSource& src, int frames, const Region& r)
{
    std::vector<float> l ((size_t) frames, 0.0f), rgt ((size_t) frames, 0.0f);
    float* out[2] { l.data(), rgt.data() };
    v.render (src.channels, 1, (int64_t) src.data.size(), out, 2, frames, r);
    return l;
}

static void testEnvelopeClamps()
{
    const auto e = clampEnvelope ({ -5.0f, 99999.0f, 2.0f, NAN });
    CHECK (near (e.attackMs, 0.0));
    CHECK (near (e.decayMs, kMaxEnvelopeMs));
    CHECK (near (e.sustain, 1.0));
    CHECK (near (e.releaseMs, kDefaultReleaseMs));
}

static void testEnvelopeDefaultsAreFlat()
{
    // No attack, full sustain: exactly 1.0 from the first frame.
    Envelope env;
    env.setParameters ({}, 48000.0);
    env.noteOn();
    for (int i = 0; i < 1000; ++i)
        CHECK (near (env.next(), 1.0));
    CHECK (! env.isFinished());
}

static void testEnvelopeStages()
{
    // At 1 kHz, 1 ms = 1 frame.
    Envelope env;
    env.setParameters ({ 10.0f, 10.0f, 0.5f, 20.0f }, 1000.0);
    env.noteOn();

    std::vector<float> out;
    for (int i = 0; i < 40; ++i)
        out.push_back (env.next());

    CHECK (near (out[0], 0.0, 1e-5));
    CHECK (near (out[5], 0.5, 1e-5));  // halfway up
    CHECK (near (out[10], 1.0, 1e-5)); // peak
    CHECK (near (out[15], 0.75, 1e-5)); // halfway down to sustain
    CHECK (near (out[20], 0.5, 1e-5));
    CHECK (near (out[39], 0.5, 1e-5)); // holds
    for (size_t i = 1; i <= 10; ++i)
        CHECK (out[i] >= out[i - 1]);

    // Release from 0.5 to 0 over 20 frames.
    env.noteOff();
    CHECK (env.isReleasing());
    CHECK (near (env.next(), 0.5, 1e-5));
    for (int i = 0; i < 9; ++i)
        env.next();
    CHECK (near (env.next(), 0.25, 1e-4));
    for (int i = 0; i < 12 && ! env.isFinished(); ++i)
        env.next();
    CHECK (env.isFinished());

    // Release during the attack starts from where the level is, not from 1.
    env.noteOn();
    for (int i = 0; i < 5; ++i)
        env.next();
    env.noteOff();
    CHECK (env.next() <= 0.5f + 1e-5f);
}

static void testEnvelopeSustainGlides()
{
    Envelope env;
    env.setParameters ({}, 48000.0);
    env.noteOn();
    env.next();
    env.setParameters ({ 0.0f, 0.0f, 0.0f, 0.0f }, 48000.0);
    // Sustain moved to 0: glides there in ~5 ms instead of jumping.
    float previous = env.next();
    CHECK (previous > 0.9f);
    for (int i = 0; i < 400; ++i)
    {
        const float v = env.next();
        CHECK (previous - v < 0.01f);
        previous = v;
    }
    CHECK (near (previous, 0.0, 1e-5));
}

static void testVoiceEnvelopeAttack()
{
    OnesSource src (1000);
    Region r { 0.0, 1000.0, 0.0, 1000.0, false };
    Voice v;
    v.setEnvelope ({ 100.0f, 0.0f, 1.0f, 0.0f }, 1000.0);
    v.trigger (r, 1.0, 1.0f);
    const auto out = renderOnes (v, src, 200, r);
    CHECK (near (out[0], 0.0, 1e-5));
    CHECK (near (out[50], 0.5, 1e-4));
    CHECK (near (out[150], 1.0, 1e-5));
}

static void testVoiceOneShotReleaseFadesIntoEnd()
{
    // One-shot of 1000 frames with a 100 ms (100 frame) release: the last 100
    // frames fade to silence, finishing at End.
    OnesSource src (2000);
    Region r { 0.0, 1000.0, 0.0, 1000.0, false };
    Voice v;
    v.setEnvelope ({ 0.0f, 0.0f, 1.0f, 100.0f }, 1000.0);
    v.trigger (r, 1.0, 1.0f);
    const auto out = renderOnes (v, src, 1100, r);
    CHECK (near (out[0], 1.0));
    CHECK (near (out[899], 1.0));
    CHECK (near (out[950], 0.5, 1e-3));
    CHECK (out[999] < 0.02f);
    CHECK (near (out[1000], 0.0));
    CHECK (! v.isActive());
}

static void testVoiceLoopReleaseOnNoteOff()
{
    OnesSource src (1000);
    Region r { 0.0, 1000.0, 0.0, 100.0, true };
    Voice v;
    v.setEnvelope ({ 0.0f, 0.0f, 1.0f, 200.0f }, 1000.0);
    v.trigger (r, 1.0, 1.0f);
    CHECK (near (renderOnes (v, src, 500, r)[499], 1.0)); // loops at full level

    v.release();
    const auto tail = renderOnes (v, src, 300, r);
    CHECK (near (tail[0], 1.0, 1e-5));
    CHECK (near (tail[100], 0.5, 1e-3));
    CHECK (near (tail[250], 0.0));
    CHECK (! v.isActive());

    // With no release set, note-off is the old short fade.
    v.setEnvelope ({}, 1000.0);
    v.trigger (r, 1.0, 1.0f);
    renderOnes (v, src, 10, r);
    v.release();
    renderOnes (v, src, Voice::kFadeFrames + 4, r);
    CHECK (! v.isActive());
}

// --- Following a host's transport ------------------------------------------

// A hit, as a frame count since the run started.
struct HostRun
{
    std::vector<int64_t> hits;
    int64_t frames = 0;

    void block (Sequencer& seq, const HostPosition& host, double sr, int numFrames, int track = 0)
    {
        StepEvent events[64];
        const int n = seq.advanceWithHost (host, sr, numFrames, events, 64);
        for (int i = 0; i < n; ++i)
        {
            CHECK (events[i].offset >= 0 && events[i].offset < numFrames);
            CHECK (i == 0 || events[i].offset >= events[i - 1].offset);
            if (events[i].track == track)
                hits.push_back (frames + events[i].offset);
        }
        frames += numFrames;
    }
};

static HostPosition hostAt (double beat, double bpm = 120.0)
{
    HostPosition host;
    host.beat = beat;
    host.bpm = bpm;
    host.playing = true;
    return host;
}

static void testHostMatchesOwnClock()
{
    // From beat 0, following a host gives the same frames as the own clock.
    for (const int blockSize : { 32, 441, 512, 1000 })
    {
        Sequencer own, following;
        for (auto* s : { &own, &following })
            s->setPattern (0, 0x5a35u, 15, NoteValue::sixteenth);
        own.setBpm (97.0);
        own.setPlaying (true);

        const int64_t total = 44100 * 20;
        const auto expected = runSequencer (own, 0, 44100.0, total / blockSize * blockSize, blockSize);

        HostRun run;
        for (int64_t f = 0; f + blockSize <= total; f += blockSize)
            run.block (following, hostAt ((double) f * 97.0 / 60.0 / 44100.0, 97.0), 44100.0, blockSize);

        CHECK (run.hits.size() == expected.size());
        for (size_t i = 0; i < std::min (run.hits.size(), expected.size()); ++i)
            CHECK (std::abs (run.hits[i] - expected[i]) <= 1);
    }
}

static void testHostStartsAnywhere()
{
    // Steps belong to the song position: at 120 BPM and 48 kHz a beat is 24000 frames.
    Sequencer seq;
    seq.setPattern (0, 0b0010u, 4, NoteValue::quarter); // beats 1, 5, 9...

    HostRun mid;
    for (int i = 0; i < 100; ++i)
        mid.block (seq, hostAt (4.5 + i * 480 / 24000.0), 48000.0, 480);
    CHECK (mid.hits.size() == 1 && mid.hits[0] == 12000);
    CHECK (seq.isPlaying());
    CHECK (seq.stepAt (0, seq.getBeatPosition()) == 2); // beat 6.5

    // Starting a rounding error past a step still plays it, once.
    for (const double error : { -1.0e-9, 0.0, 1.0e-9 })
    {
        Sequencer s;
        s.setPattern (0, 0b0010u, 4, NoteValue::quarter);
        HostRun run;
        for (int i = 0; i < 10; ++i)
            run.block (s, hostAt (5.0 + error + i * 480 / 24000.0), 48000.0, 480);
        CHECK (run.hits.size() == 1 && run.hits[0] == 0);
    }

    // Jumping somewhere else plays from there.
    HostRun jump;
    jump.block (seq, hostAt (2.0), 48000.0, 480);
    jump.block (seq, hostAt (9.0), 48000.0, 480);
    jump.block (seq, hostAt (1.0), 48000.0, 480);
    CHECK (jump.hits.size() == 2 && jump.hits[0] == 480 && jump.hits[1] == 960);
}

static void testHostStoppedCountInAndPatternOff()
{
    Sequencer seq;
    seq.setPattern (0, 0xfu, 4, NoteValue::quarter);

    HostRun run;
    auto stopped = hostAt (0.0);
    stopped.playing = false;
    run.block (seq, stopped, 48000.0, 480);
    CHECK (run.hits.empty() && ! seq.isPlaying());

    // A count-in before the song is silent; beat 0 plays.
    HostRun countIn;
    for (int i = 0; i < 101; ++i)
        countIn.block (seq, hostAt (-2.0 + i * 480 / 24000.0), 48000.0, 480);
    CHECK (countIn.hits.size() == 1 && countIn.hits[0] == 48000);

    // Pattern off: the clock moves on, silently.
    seq.setPatternOn (false);
    HostRun off;
    off.block (seq, hostAt (8.0), 48000.0, 48000);
    CHECK (off.hits.empty() && seq.isPlaying());
    CHECK (near (seq.getBeatPosition(), 10.0));
}

static void testHostLoop()
{
    // A 1-beat loop (beats 4 to 5) with a hit on every beat and a block size
    // that does not divide it: exactly one hit each time round.
    constexpr int blockSize = 500, beatFrames = 24000;
    for (const bool tellsLoop : { true, false })
        for (const bool blockAligned : { true, false })
        {
            if (! tellsLoop && ! blockAligned)
                continue; // a mid-block wrap cannot be known without the loop points

            Sequencer seq;
            seq.setPattern (0, 0xffu, 8, NoteValue::quarter);
            HostRun run;
            int64_t songFrame = 0; // since beat 4
            for (int i = 0; i < 480; ++i)
            {
                int n = blockSize - (blockAligned ? 0 : 7);
                auto host = hostAt (4.0 + (double) songFrame / beatFrames);
                host.looping = tellsLoop;
                host.loopStart = 4.0;
                host.loopEnd = 5.0;
                run.block (seq, host, 48000.0, n);
                songFrame = (songFrame + n) % beatFrames;
            }
            CHECK (run.hits.size() == (size_t) ((run.frames - 1) / beatFrames + 1));
            for (size_t i = 0; i < run.hits.size(); ++i)
                CHECK (std::abs (run.hits[i] - (int64_t) i * beatFrames) <= 1);
        }

    // A host that only wraps between blocks reports the loop start next.
    // The step there has already played, so it must not play again.
    Sequencer seq;
    seq.setPattern (0, 0xffu, 8, NoteValue::quarter);
    HostRun run;
    auto host = hostAt (5.0 - 100.0 / beatFrames);
    host.looping = true;
    host.loopStart = 4.0;
    host.loopEnd = 5.0;
    run.block (seq, host, 48000.0, blockSize);
    host.beat = 4.0;
    run.block (seq, host, 48000.0, blockSize);
    CHECK (run.hits.size() == 1 && std::abs (run.hits[0] - 100) <= 1);
}

static void testHostTempoRamp()
{
    // The tempo changes on every block, so each block's end is only a guess
    // at where the next one starts. Every step still plays exactly once.
    for (const double direction : { 1.0, -1.0 })
    {
        Sequencer seq;
        seq.setPattern (0, 0xffffu, 16, NoteValue::sixteenth);
        HostRun run;
        double beat = 0.0, bpm = 140.0;
        for (int i = 0; i < 3000; ++i)
        {
            const double nextBpm = bpm + direction * 0.02;
            run.block (seq, hostAt (beat, bpm), 44100.0, 256);
            beat += 256.0 * 0.5 * (bpm + nextBpm) / 60.0 / 44100.0; // the true ramp
            bpm = nextBpm;
        }
        const auto expected = (int64_t) std::floor (beat / 0.25) + 1;
        CHECK (std::abs ((int64_t) run.hits.size() - expected) <= 1);
        for (size_t i = 1; i < run.hits.size(); ++i)
        {
            const auto gap = run.hits[i] - run.hits[i - 1];
            CHECK (gap > 2500 && gap < 9000);
        }
    }
}

static void testInsertEvent()
{
    StepEvent events[3];
    int n = 0;
    n = insertEvent (events, n, 3, { 50, 0, 0 });
    n = insertEvent (events, n, 3, { 10, 1, -1, 0.5f, true });
    n = insertEvent (events, n, 3, { 10, 1, -1, 0.5f, false }); // a retrigger keeps its order
    CHECK (n == 3);
    CHECK (events[0].noteOff && ! events[1].noteOff && events[2].offset == 50);
    CHECK (insertEvent (events, n, 3, {}) == 3); // full
}

int main()
{
    testStepLengths();
    testLanesStayAligned();
    testClamps();
    testMidiMap();
    testPatternCycle();
    testPatternBars();
    testRegionNormalise();
    testOneShot();
    testLoop();
    testPlaybackRate();
    testSequencerTiming();
    testSequencerBlockSizeIndependent();
    testSequencerPolymeter();
    testSequencerMuteAndStop();
    testHostMatchesOwnClock();
    testHostStartsAnywhere();
    testHostStoppedCountInAndPatternOff();
    testHostLoop();
    testHostTempoRamp();
    testInsertEvent();
    testVolumeAndPanLaws();
    testMuteAndSolo();
    testGainRampIsSmooth();
    testVoiceAppliesMix();
    testPitchMath();
    testVoicePitchChangeWhilePlaying();
    testFilterClamps();
    testFilterResponses();
    testFilterSmoothing();
    testFilterTypeCrossfade();
    testVoiceAppliesFilter();
    testStretchMath();
    testStretchGuess();
    testTimeStretchKeepsPitch();
    testEnvelopeClamps();
    testEnvelopeDefaultsAreFlat();
    testEnvelopeStages();
    testEnvelopeSustainGlides();
    testVoiceEnvelopeAttack();
    testVoiceOneShotReleaseFadesIntoEnd();
    testVoiceLoopReleaseOnNoteOff();

    if (failures == 0)
        std::printf ("All core tests passed\n");

    return failures == 0 ? 0 : 1;
}
