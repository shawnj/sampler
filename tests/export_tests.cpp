// Tests for the offline pattern exporter (needs JUCE for the engine and file writers).

#include "engine/PatternExporter.h"

#include <cmath>
#include <cstdio>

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

static bool near (double a, double b, double eps = 1e-4) { return std::abs (a - b) < eps; }

constexpr double rate = 48000.0;  // at 120 BPM a sixteenth is exactly 6000 frames
constexpr int sixteenth = 6000;

// A mono sample of `length` frames, all at `value`.
static std::shared_ptr<const SampleData> makeSample (int length, float value = 1.0f, double sampleRate = rate)
{
    auto s = std::make_shared<SampleData>();
    s->buffer.setSize (1, length);
    for (int i = 0; i < length; ++i)
        s->buffer.setSample (0, i, value);
    s->sampleRate = sampleRate;
    return s;
}

static exporter::Track makeTrack (std::shared_ptr<const SampleData> sample, uint32_t mask, int steps,
                                  sampler::NoteValue nv = sampler::NoteValue::sixteenth)
{
    exporter::Track t;
    const double len = (double) sample->getLength();
    t.sample = std::move (sample);
    t.region = { 0.0, len, 0.0, len, false };
    t.stepMask = mask;
    t.numSteps = steps;
    t.noteValue = nv;
    return t;
}

static bool silent (const juce::AudioBuffer<float>& b, int start, int end)
{
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
        for (int i = start; i < end; ++i)
            if (std::abs (b.getSample (ch, i)) > 1.0e-6f)
                return false;
    return true;
}

// Index of the first non-silent frame at or after `from`, or -1.
static int firstSound (const juce::AudioBuffer<float>& b, int from)
{
    for (int i = from; i < b.getNumSamples(); ++i)
        if (std::abs (b.getSample (0, i)) > 1.0e-6f || std::abs (b.getSample (1, i)) > 1.0e-6f)
            return i;
    return -1;
}

static void testHitsLandOnTheGrid()
{
    exporter::Pattern p;
    p.bpm = 120.0;
    p.tracks[0] = makeTrack (makeSample (64), 0b00010001u, 8); // steps 1 and 5 of 8 sixteenths

    exporter::Options o;
    o.sampleRate = rate;
    CHECK (exporter::lengthInSixteenths (p, o) == 8);
    CHECK (exporter::lengthInFrames (p, o) == 8 * sixteenth);

    const auto b = exporter::renderToBuffer (p, rate, exporter::lengthInFrames (p, o));
    CHECK (b.getNumChannels() == 2);
    CHECK (b.getNumSamples() == 8 * sixteenth);
    CHECK (firstSound (b, 0) == 0);
    CHECK (near (b.getSample (0, 10), 1.0) && near (b.getSample (1, 10), 1.0)); // unity at centre
    CHECK (silent (b, 64, 4 * sixteenth));
    CHECK (firstSound (b, 64) == 4 * sixteenth);
    CHECK (silent (b, 4 * sixteenth + 64, b.getNumSamples()));
}

static void testMixSettingsApply()
{
    exporter::Pattern p;
    p.tracks[0] = makeTrack (makeSample (64), 1u, 16);
    p.tracks[0].volumeDb = -6.0f;
    p.tracks[0].pan = -1.0f; // hard left

    auto b = exporter::renderToBuffer (p, rate, 16 * sixteenth);
    const auto expectedLeft = sampler::trackGains (-6.0f, -1.0f).left;
    CHECK (near (b.getSample (0, 10), expectedLeft, 1e-3));
    CHECK (std::abs (b.getSample (1, 10)) < 1e-4f);

    // Muted lanes are left out.
    p.tracks[0].muted = true;
    b = exporter::renderToBuffer (p, rate, 16 * sixteenth);
    CHECK (silent (b, 0, b.getNumSamples()));

    // Pitch +12 plays the sample at double speed: 64 frames become 32.
    p.tracks[0] = makeTrack (makeSample (64), 1u, 16);
    p.tracks[0].pitchSemitones = 12.0f;
    b = exporter::renderToBuffer (p, rate, 16 * sixteenth);
    CHECK (firstSound (b, 0) == 0);
    CHECK (firstSound (b, 33) == -1);

    // A low-pass filter changes the sound.
    p.tracks[0] = makeTrack (makeSample (4000, 0.5f), 1u, 16);
    const auto dry = exporter::renderToBuffer (p, rate, 16 * sixteenth);
    p.tracks[0].filterType = sampler::FilterType::lowPass;
    p.tracks[0].filterCutoff = 100.0f;
    const auto wet = exporter::renderToBuffer (p, rate, 16 * sixteenth);
    CHECK (std::abs (wet.getSample (0, 5) - dry.getSample (0, 5)) > 0.1f);

    // Samples at another rate are resampled to the export rate.
    p.tracks[0] = makeTrack (makeSample (2400, 1.0f, 24000.0), 1u, 16);
    b = exporter::renderToBuffer (p, rate, 16 * sixteenth);
    CHECK (firstSound (b, 4790) == 4790);
    CHECK (firstSound (b, 4802) == -1);
}

static void testCycleAndBars()
{
    exporter::Pattern p;
    p.tracks[0] = makeTrack (makeSample (64), 1u, 16);                              // 16 sixteenths
    p.tracks[1] = makeTrack (makeSample (64), 1u, 3, sampler::NoteValue::quarter);  // 12 sixteenths
    exporter::Options o;
    CHECK (exporter::lengthInSixteenths (p, o) == 48);

    // A muted or empty lane does not stretch the cycle.
    p.tracks[2] = makeTrack (makeSample (64), 1u, 5, sampler::NoteValue::eighth);
    p.tracks[2].muted = true;
    p.tracks[3].numSteps = 7;
    CHECK (exporter::lengthInSixteenths (p, o) == 48);

    // Every lane hits again at the start of the second cycle.
    const auto b = exporter::renderToBuffer (p, rate, 2 * 48 * sixteenth);
    CHECK (firstSound (b, 12 * sixteenth + 100) == 16 * sixteenth); // lane 1 again (12 is lane 2's second hit)
    CHECK (near (b.getSample (0, 48 * sixteenth + 10), 2.0, 1e-3)); // both lanes together

    o.bars = 3;
    CHECK (exporter::lengthInSixteenths (p, o) == 48);
    o.bars = 999;
    CHECK (exporter::lengthInSixteenths (p, o) == sampler::kMaxExportSixteenths);

    // Nothing sounding: one bar.
    exporter::Pattern empty;
    o.bars = 0;
    CHECK (exporter::lengthInSixteenths (empty, o) == 16);

    // BPM sets the length: 90 BPM, 1 bar at 44.1 kHz = 2.666.. s.
    empty.bpm = 90.0;
    o.sampleRate = 44100.0;
    CHECK (exporter::lengthInFrames (empty, o) == 117600);
}

static void testStemsSumToMix()
{
    exporter::Pattern p;
    p.tracks[0] = makeTrack (makeSample (3000, 0.3f), 0b0101u, 4);
    p.tracks[4] = makeTrack (makeSample (2000, 0.2f), 0b0110u, 4);
    p.tracks[4].pan = 0.5f;
    p.tracks[5] = makeTrack (makeSample (9000, 0.1f), 0b1111u, 4, sampler::NoteValue::eighth);
    p.tracks[5].volumeDb = 3.0f;

    const int len = 16 * sixteenth;
    const auto mix = exporter::renderToBuffer (p, rate, len);
    juce::AudioBuffer<float> sum (2, len);
    sum.clear();
    for (int t : { 0, 4, 5 })
    {
        const auto stem = exporter::renderToBuffer (p, rate, len, false, t);
        CHECK (stem.getNumSamples() == len);
        CHECK (! silent (stem, 0, len));
        for (int ch = 0; ch < 2; ++ch)
            sum.addFrom (ch, 0, stem, ch, 0, len);
    }

    float worst = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < len; ++i)
            worst = juce::jmax (worst, std::abs (sum.getSample (ch, i) - mix.getSample (ch, i)));
    CHECK (worst < 1.0e-5f);

    // Tracks 5 and 6 really play.
    CHECK (! silent (exporter::renderToBuffer (p, rate, len, false, 5), 0, len));
}

static void testSoloApplies()
{
    exporter::Pattern p;
    p.tracks[0] = makeTrack (makeSample (64), 1u, 16);      // hits at step 1
    p.tracks[1] = makeTrack (makeSample (64), 0b10000u, 16); // hits at step 5
    p.tracks[2] = makeTrack (makeSample (64), 1u, 3, sampler::NoteValue::quarter);
    const int len = 16 * sixteenth;

    // Solo track 2: track 1 is left out of the mix.
    p.tracks[1].soloed = true;
    CHECK (p.anySoloed());
    CHECK (! p.sounds (0));
    CHECK (p.sounds (1));
    CHECK (! p.sounds (2));
    auto b = exporter::renderToBuffer (p, rate, len);
    CHECK (silent (b, 0, 4 * sixteenth));
    CHECK (firstSound (b, 0) == 4 * sixteenth);

    // A track silenced by solo does not stretch the cycle (track 3 would make it 48).
    exporter::Options o;
    CHECK (exporter::lengthInSixteenths (p, o) == 16);

    // Mute wins over solo.
    p.tracks[1].muted = true;
    CHECK (! p.sounds (1));
    b = exporter::renderToBuffer (p, rate, len);
    CHECK (silent (b, 0, len));
}

static void testRingOut()
{
    exporter::Pattern p;
    p.tracks[0] = makeTrack (makeSample (20000), 0b1000u, 4); // last step of 4, rings past the end
    const int len = 4 * sixteenth;

    const auto tight = exporter::renderToBuffer (p, rate, len, false);
    CHECK (tight.getNumSamples() == len);

    const auto rung = exporter::renderToBuffer (p, rate, len, true);
    CHECK (rung.getNumSamples() >= 3 * sixteenth + 20000);
    CHECK (rung.getNumSamples() < 3 * sixteenth + 20000 + 600);
    CHECK (silent (rung, 3 * sixteenth + 20000, rung.getNumSamples()));

    // A loop stops with a short fade instead of ringing for ever.
    p.tracks[0].region.loop = true;
    const auto looped = exporter::renderToBuffer (p, rate, len, true);
    CHECK (looped.getNumSamples() > len);
    CHECK (looped.getNumSamples() < len + 2000);
}

static void testWritesFiles()
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("sampler-export-test-" + juce::String (juce::Random::getSystemRandom().nextInt64()));
    dir.createDirectory();

    exporter::Pattern p;
    p.tracks[0] = makeTrack (makeSample (64), 1u, 16);
    p.tracks[0].name = "Kick";
    p.tracks[1] = makeTrack (makeSample (64), 0b10u, 16);
    p.tracks[1].name = "Sn/are"; // not a legal file name character
    p.tracks[2] = makeTrack (makeSample (64), 0u, 16); // no steps: no stem
    p.tracks[2].name = "Unused";

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    {
        exporter::Options o;
        o.format = exporter::Format::wav;
        o.bitDepth = 24;
        o.sampleRate = 48000.0;
        o.stems = true;

        exporter::Result r;
        CHECK (exporter::exportPattern (p, o, dir.getChildFile ("Beat"), r).isEmpty());
        CHECK (! r.cancelled);
        CHECK (r.files.size() == 3);
        CHECK (r.files[0] == dir.getChildFile ("Beat.wav"));
        CHECK (r.files[1].getFileName() == "Beat - 1 Kick.wav");
        CHECK (r.files[2].getFileName().startsWith ("Beat - 2 Sn"));
        CHECK (near (r.peak, 1.0, 1e-3));
        CHECK (! r.clipped (o));

        for (const auto& f : r.files)
        {
            CHECK (f.existsAsFile());
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));
            CHECK (reader != nullptr);
            if (reader == nullptr)
                continue;
            CHECK (juce::approximatelyEqual (reader->sampleRate, 48000.0));
            CHECK (reader->bitsPerSample == 24);
            CHECK (reader->numChannels == 2);
            CHECK (reader->lengthInSamples == 16 * sixteenth);
        }

        // Exporting again replaces the files rather than appending to them.
        CHECK (exporter::exportPattern (p, o, dir.getChildFile ("Beat.wav"), r).isEmpty());
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (dir.getChildFile ("Beat.wav")));
        CHECK (reader != nullptr && reader->lengthInSamples == 16 * sixteenth);
    }

    {
        exporter::Options o;
        o.format = exporter::Format::aiff;
        o.bitDepth = 16;
        o.sampleRate = 44100.0;
        o.bars = 2;

        exporter::Result r;
        const auto error = exporter::exportPattern (p, o, dir.getChildFile ("Beat.wav"), r);
        if (error.isNotEmpty())
            std::printf ("%s\n", error.toRawUTF8());
        CHECK (error.isEmpty());
        CHECK (r.files.size() == 1);
        CHECK (r.files[0].getFileName() == "Beat.aif");

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (r.files[0]));
        CHECK (reader != nullptr);
        if (reader != nullptr)
        {
            CHECK (reader->getFormatName().containsIgnoreCase ("AIFF"));
            CHECK (juce::approximatelyEqual (reader->sampleRate, 44100.0));
            CHECK (reader->bitsPerSample == 16);
            CHECK (reader->lengthInSamples == 2 * 88200); // 2 bars at 120 BPM = 4 s
        }
    }

    {
        // Loud enough to clip in an integer format, but not in 32-bit float.
        exporter::Pattern loud;
        loud.tracks[0] = makeTrack (makeSample (64), 1u, 16);
        loud.tracks[1] = makeTrack (makeSample (64), 1u, 16);
        exporter::Options o;
        exporter::Result r;
        CHECK (exporter::exportPattern (loud, o, dir.getChildFile ("Loud"), r).isEmpty());
        CHECK (r.peak > 1.9f);
        CHECK (r.clipped (o));
        o.bitDepth = 32;
        CHECK (! r.clipped (o));
    }

    {
        // Cancelling removes the partly written files.
        exporter::Options o;
        o.stems = true;
        o.bars = 8;
        exporter::Result r;
        const auto error = exporter::exportPattern (p, o, dir.getChildFile ("Cancelled"), r,
                                                    [] (double progress) { return progress < 0.5; });
        CHECK (error.isEmpty());
        CHECK (r.cancelled);
        CHECK (r.files.isEmpty());
        CHECK (! dir.getChildFile ("Cancelled.wav").exists());
        CHECK (! dir.getChildFile ("Cancelled - 1 Kick.wav").exists());
    }

    dir.deleteRecursively();
}

// A mono sine sample of `length` frames.
static std::shared_ptr<const SampleData> makeSine (int length, double hz = 440.0)
{
    auto s = std::make_shared<SampleData>();
    s->buffer.setSize (1, length);
    for (int i = 0; i < length; ++i)
        s->buffer.setSample (0, i, 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / rate));
    s->sampleRate = rate;
    return s;
}

// Index just past the last frame louder than `threshold`.
static int soundEnd (const juce::AudioBuffer<float>& b, float threshold = 0.05f)
{
    for (int i = b.getNumSamples(); --i >= 0;)
        if (std::abs (b.getSample (0, i)) > threshold)
            return i + 1;
    return 0;
}

static void testStretchToBpm()
{
    // One beat at 100 BPM (0.6 s), played once at 120 BPM.
    exporter::Pattern p;
    p.bpm = 120.0;
    p.tracks[0] = makeTrack (makeSine (28800), 1u, 32); // 2 bars: no retrigger inside the render
    const int frames = 48000;

    // Off: it plays its own length.
    auto b = exporter::renderToBuffer (p, rate, frames);
    CHECK (std::abs (soundEnd (b) - 28800) < 200);

    // On, 1 beat: it lasts one beat at 120 BPM, 0.5 s.
    p.tracks[0].stretchOn = true;
    p.tracks[0].stretchBeats = 1.0;
    b = exporter::renderToBuffer (p, rate, frames);
    CHECK (std::abs (soundEnd (b) - 24000) < 600);

    // 2 beats: 1 s.
    p.tracks[0].stretchBeats = 2.0;
    b = exporter::renderToBuffer (p, rate, frames + 4000);
    CHECK (std::abs (soundEnd (b) - 48000) < 600);

    // Pitch up an octave still lasts the set beats.
    p.tracks[0].stretchBeats = 1.0;
    p.tracks[0].pitchSemitones = 12.0f;
    b = exporter::renderToBuffer (p, rate, frames);
    CHECK (std::abs (soundEnd (b) - 24000) < 600);

    // Stems stretch too.
    p.tracks[0].pitchSemitones = 0.0f;
    b = exporter::renderToBuffer (p, rate, frames, false, 0);
    CHECK (std::abs (soundEnd (b) - 24000) < 600);
}

static void testSilencingCutsRingingSound()
{
    // Muting or soloing another lane cuts a sound that is already playing
    // straight away, rather than letting it ring to its end.
    SamplerEngine engine;
    engine.setSample (0, makeSample (48000)); // one second
    engine.prepare (rate);
    engine.trigger (0, 1.0f);

    juce::AudioBuffer<float> out (2, 2048);
    auto renderBlock = [&] (int start)
    {
        float* ptrs[] { out.getWritePointer (0, start), out.getWritePointer (1, start) };
        engine.render (ptrs, 2, 512);
    };

    out.clear();
    renderBlock (0);
    CHECK (! silent (out, 0, 512));

    engine.setSilenced (0, true);
    renderBlock (512);
    CHECK (silent (out, 512 + 200, 1024)); // faded out within a few ms
    renderBlock (1024);
    CHECK (silent (out, 1024, 1536));

    // While silenced, a new hit (e.g. a MIDI pad) still plays.
    engine.trigger (0, 1.0f);
    renderBlock (1536);
    CHECK (! silent (out, 1536, 2048));
}

static void testLiveStretchWorker()
{
    // The app's engine stretches on its worker thread and plays the original
    // until the stretched copy is ready.
    SamplerEngine engine;
    engine.setSample (0, makeSine (28800));
    engine.setTempo (120.0);
    CHECK (! engine.isStretchOn (0));
    CHECK (! engine.isStretchReady (0));

    engine.setStretch (0, true, 1.0);
    CHECK (engine.isStretchOn (0));
    for (int i = 0; i < 500 && ! engine.isStretchReady (0); ++i)
        juce::Thread::sleep (10);
    CHECK (engine.isStretchReady (0));

    engine.prepare (rate);
    engine.trigger (0, 1.0f);
    juce::AudioBuffer<float> out (2, 48000);
    out.clear();
    for (int done = 0; done < out.getNumSamples(); done += 512)
    {
        const int n = juce::jmin (512, out.getNumSamples() - done);
        float* ptrs[] { out.getWritePointer (0, done), out.getWritePointer (1, done) };
        engine.render (ptrs, 2, n);
    }
    CHECK (std::abs (soundEnd (out) - 24000) < 600);

    // A tempo change makes a new copy.
    engine.setTempo (60.0);
    CHECK (! engine.isStretchReady (0));
    for (int i = 0; i < 500 && ! engine.isStretchReady (0); ++i)
        juce::Thread::sleep (10);
    CHECK (engine.isStretchReady (0));

    // Loading a sample turns it off.
    engine.setSample (0, makeSine (1000));
    CHECK (! engine.isStretchOn (0));
}

static void testEnvelopeApplies()
{
    // One hit of a 12000-frame sample with a 50 ms attack, 50 ms decay to 50%,
    // and a 25 ms release that fades into the sample's end (one-shot).
    exporter::Pattern p;
    p.tracks[0] = makeTrack (makeSample (12000), 0b1u, 4);
    p.tracks[0].pan = 0.0f;
    p.tracks[0].envelope = { 50.0f, 50.0f, 0.5f, 25.0f };
    const int len = 4 * sixteenth;

    const auto b = exporter::renderToBuffer (p, rate, len);
    CHECK (near (b.getSample (0, 0), 0.0));
    CHECK (near (b.getSample (0, 1200), 0.5, 1e-3));  // halfway up the attack
    CHECK (near (b.getSample (0, 2400), 1.0, 1e-3));  // peak
    CHECK (near (b.getSample (0, 3600), 0.75, 1e-3)); // halfway down the decay
    CHECK (near (b.getSample (0, 6000), 0.5, 1e-3));  // sustain
    CHECK (near (b.getSample (0, 12000 - 600), 0.25, 1e-2)); // halfway through the end fade
    CHECK (silent (b, 12000, len));

    // A loop releases over the release time when the export rings out.
    p.tracks[0].region.loop = true;
    p.tracks[0].envelope = { 0.0f, 0.0f, 1.0f, 500.0f };
    const auto looped = exporter::renderToBuffer (p, rate, len, true);
    CHECK (looped.getNumSamples() >= len + 24000 - 64);
    CHECK (looped.getNumSamples() < len + 24000 + 2000);
    CHECK (near (looped.getSample (0, len + 12000), 0.5, 2e-3));
}

// --- What a plugin needs from the engine ------------------------------------

static void testNotesAtExactFrames()
{
    SamplerEngine engine (false);
    engine.prepare (rate);
    engine.setSample (0, makeSample (48000));
    engine.setRegion (0, { 0.0, 48000.0, 0.0, 48000.0, true });
    engine.setLooping (0, true);

    juce::AudioBuffer<float> out (2, 2000);
    out.clear();
    const sampler::StepEvent events[] { { 300, 0, -1, 0.5f, false }, { 1200, 0, -1, 0.0f, true } };
    engine.render (out.getArrayOfWritePointers(), 2, out.getNumSamples(), events, 2);

    CHECK (silent (out, 0, 300));
    CHECK (near (out.getSample (0, 300), 0.375)); // the velocity curve: 0.5 * 0.25 + 0.5 * 0.5
    CHECK (near (out.getSample (0, 1199), 0.375));
    CHECK (silent (out, 1200 + sampler::Voice::kFadeFrames + 1, 2000)); // note-off ends a loop

    // A one-shot plays on after its note-off.
    engine.setLooping (0, false);
    out.clear();
    engine.render (out.getArrayOfWritePointers(), 2, out.getNumSamples(), events, 2);
    CHECK (near (out.getSample (0, 1999), 0.375));
}

static void testTrackOutputs()
{
    SamplerEngine engine (false);
    engine.prepare (rate);
    engine.setSample (0, makeSample (48000, 0.5f));
    engine.setSample (1, makeSample (48000, 0.25f));

    juce::AudioBuffer<float> main (2, 500), own (2, 500);
    main.clear();
    own.clear();
    SamplerEngine::TrackOuts outs;
    outs[1] = { own.getWritePointer (0), own.getWritePointer (1) };
    const sampler::StepEvent events[] { { 100, 0, 0 }, { 100, 1, 0 } };
    engine.render (main.getArrayOfWritePointers(), 2, 500, events, 2, &outs);

    // Track 2 is on its own output and not in the mix.
    for (int ch = 0; ch < 2; ++ch)
    {
        CHECK (near (main.getSample (ch, 499), 0.5));
        CHECK (near (own.getSample (ch, 499), 0.25));
    }
    CHECK (silent (own, 0, 100));

    // Back in the mix.
    main.clear();
    engine.render (main.getArrayOfWritePointers(), 2, 500);
    CHECK (near (main.getSample (0, 250), 0.75));
}

static void testOfflineWaitsForStretch()
{
    // Each tempo change needs a new stretch. Offline, the very next block
    // already plays it: one beat of sound at every tempo, then silence.
    SamplerEngine engine (true);
    engine.prepare (rate);
    engine.setOfflineRendering (true);
    engine.setSample (0, makeSample (24000));
    engine.setStretch (0, true, 1.0);

    for (const double bpm : { 90.0, 150.0, 75.0, 120.0 })
    {
        engine.setTempo (bpm);
        const int beat = (int) (rate * 60.0 / bpm);
        juce::AudioBuffer<float> out (2, beat + 4800);
        out.clear();
        const sampler::StepEvent hit { 0, 0, 0 };
        for (int done = 0; done < out.getNumSamples(); done += 512)
        {
            float* channels[] { out.getWritePointer (0, done), out.getWritePointer (1, done) };
            engine.render (channels, 2, juce::jmin (512, out.getNumSamples() - done), &hit, done == 0 ? 1 : 0);
        }

        int last = 0;
        for (int i = 0; i < out.getNumSamples(); ++i)
            if (std::abs (out.getSample (0, i)) > 1.0e-6f)
                last = i;
        CHECK (std::abs (last - beat) <= 4);
    }
}

int main()
{
    testHitsLandOnTheGrid();
    testMixSettingsApply();
    testCycleAndBars();
    testStemsSumToMix();
    testSoloApplies();
    testRingOut();
    testWritesFiles();
    testStretchToBpm();
    testLiveStretchWorker();
    testSilencingCutsRingingSound();
    testEnvelopeApplies();
    testNotesAtExactFrames();
    testTrackOutputs();
    testOfflineWaitsForStretch();

    if (failures == 0)
        std::printf ("All export tests passed\n");

    return failures == 0 ? 0 : 1;
}
