// Tests for SamplerSession: a sampler that plays, saves and loads with no window.

#include "session/SamplerSession.h"

#include <juce_events/juce_events.h>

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

constexpr double rate = 48000.0;

// A temp folder that is removed at the end of the test.
struct Scratch
{
    Scratch() { folder.createDirectory(); }
    ~Scratch() { folder.deleteRecursively(); }

    // One second of a constant level, mono.
    juce::File makeWav (const juce::String& name) const
    {
        const auto file = folder.getChildFile (name);
        juce::AudioBuffer<float> audio (1, (int) rate);
        for (int i = 0; i < audio.getNumSamples(); ++i)
            audio.setSample (0, i, 0.5f);

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        const auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                             .withSampleRate (rate)
                                                             .withNumChannels (1)
                                                             .withBitsPerSample (24));
        CHECK (writer != nullptr && writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
        return file;
    }

    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("sampler-session-test-" + juce::String (juce::Random::getSystemRandom().nextInt64()));
};

// Plays the session the way an audio callback does, and returns the peak.
static float play (SamplerSession& session, int numFrames)
{
    constexpr int blockSize = 512;
    juce::AudioBuffer<float> block (2, blockSize);
    std::array<sampler::StepEvent, 128> events;
    float peak = 0.0f;

    for (int done = 0; done < numFrames; done += blockSize)
    {
        block.clear();
        const int n = session.sequencer.advance (rate, blockSize, events.data(), (int) events.size());
        session.engine.render (block.getArrayOfWritePointers(), 2, blockSize, events.data(), n);
        peak = juce::jmax (peak, block.getMagnitude (0, blockSize));
    }
    return peak;
}

static void testPlaysWithoutAWindow()
{
    Scratch scratch;
    SamplerSession session ({ false });
    session.engine.prepare (rate);

    CHECK (! session.hasContent());
    CHECK (session.loadSample (0, scratch.makeWav ("kick.wav")).isEmpty());
    CHECK (session.hasContent());

    session.setPattern (0, sampler::NoteValue::quarter, 4, 0b0001u);
    CHECK (play (session, 24000) < 1.0e-6f); // not playing yet

    session.setPlaying (true);
    CHECK (play (session, 24000) > 0.1f);

    session.setPlaying (false);
    play (session, 4800); // the stop fade
    CHECK (play (session, 24000) < 1.0e-6f);
}

static void testMuteAndSolo()
{
    Scratch scratch;
    SamplerSession session ({ false });
    session.engine.prepare (rate);
    CHECK (session.loadSample (0, scratch.makeWav ("kick.wav")).isEmpty());
    session.setPattern (0, sampler::NoteValue::sixteenth, 16, 0xffffu);

    auto heard = [&]
    {
        session.setPlaying (true);
        play (session, 4800); // let anything just cut fade out
        return play (session, 24000) > 0.1f;
    };

    CHECK (heard());

    session.setMuted (0, true);
    CHECK (! heard());
    session.setMuted (0, false);
    CHECK (heard());

    // Another track's solo silences this one, and only this one shows as such.
    session.setSoloed (1, true);
    CHECK (session.isSilencedBySolo (0));
    CHECK (! session.isSilencedBySolo (1));
    CHECK (! heard());

    session.setSoloed (0, true);
    CHECK (! session.isSilencedBySolo (0));
    CHECK (heard());

    // Mute wins over solo.
    session.setMuted (0, true);
    CHECK (! heard());
}

static void fillIn (SamplerSession& session, const juce::File& wav)
{
    CHECK (session.loadSample (2, wav).isEmpty());
    session.setBpm (92.5);
    session.setPattern (2, sampler::NoteValue::eighth, 5, 0b10101u);
    session.setMuted (2, true);
    session.setSoloed (4, true);
    session.setMix (2, -7.25f, 0.3f);
    session.setTrackName (2, "Snare");
    session.engine.setRegion (2, { 100.0, 40000.0, 2000.0, 30000.0, true });
    session.engine.setLooping (2, true);
    session.engine.setPitch (2, -3.0f, 15.0f);
    session.engine.setFilter (2, sampler::FilterType::highPass, 400.0f, 0.6f);
    session.engine.setEnvelope (2, { 5.0f, 60.0f, 0.5f, 250.0f });
    session.engine.setStretch (2, true, 2.0);
}

static void checkFilledIn (const SamplerSession& session)
{
    const auto state = session.capture();
    const auto& t = state.tracks[2];
    CHECK (near (state.bpm, 92.5));
    CHECK (near (session.engine.getTempo(), 92.5));
    CHECK (t.sample.getFileName() == "snare.wav");
    CHECK (t.noteValue == sampler::NoteValue::eighth);
    CHECK (t.numSteps == 5);
    CHECK (t.stepMask == 0b10101u);
    CHECK (t.muted);
    CHECK (! t.soloed);
    CHECK (state.tracks[4].soloed);
    CHECK (near (t.volumeDb, -7.25));
    CHECK (near (t.pan, 0.3));
    CHECK (near (session.engine.getVolumeDb (2), -7.25));
    CHECK (near (session.engine.getPan (2), 0.3));
    CHECK (t.name == "Snare");
    CHECK (near (t.region.start, 100.0));
    CHECK (near (t.region.end, 40000.0));
    CHECK (near (t.region.loopStart, 2000.0));
    CHECK (near (t.region.loopEnd, 30000.0));
    CHECK (t.region.loop);
    CHECK (near (t.pitchSemitones, -3.0));
    CHECK (near (t.pitchCents, 15.0));
    CHECK (t.filterType == sampler::FilterType::highPass);
    CHECK (near (t.filterCutoff, 400.0));
    CHECK (near (t.filterResonance, 0.6));
    CHECK (near (t.envelope.attackMs, 5.0));
    CHECK (near (t.envelope.decayMs, 60.0));
    CHECK (near (t.envelope.sustain, 0.5));
    CHECK (near (t.envelope.releaseMs, 250.0));
    CHECK (t.stretchOn);
    CHECK (near (t.stretchBeats, 2.0));
}

static void testSaveAndOpen()
{
    Scratch scratch;
    SamplerSession session ({ false });
    fillIn (session, scratch.makeWav ("snare.wav"));
    checkFilledIn (session);

    const auto folder = scratch.folder.getChildFile ("Beat.sampler");
    CHECK (project::save (session.capture(), folder).isEmpty());

    ProjectState state;
    CHECK (project::load (folder, state).isEmpty());
    SamplerSession opened ({ false });
    CHECK (opened.apply (state).isEmpty());
    checkFilledIn (opened);

    // Opening a project replaces everything that was there.
    CHECK (opened.apply ({}).isEmpty());
    CHECK (! opened.hasContent());
    CHECK (near (opened.getBpm(), 120.0));
    CHECK (opened.getLane (2).stepMask == 0u);
    CHECK (! opened.isSilencedBySolo (0));
}

static void testMissingSample()
{
    ProjectState state;
    state.tracks[1].sample = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("not-there.wav");
    state.tracks[1].stepMask = 0xfu;

    SamplerSession session ({ false });
    const auto problems = session.apply (state);
    CHECK (problems.size() == 1);
    CHECK (problems[0].startsWith ("Track 2: "));
    CHECK (! session.hasContent());
    CHECK (session.getLane (1).stepMask == 0xfu); // the pattern still loads
}

static void testReset()
{
    Scratch scratch;
    SamplerSession session ({ false });
    fillIn (session, scratch.makeWav ("snare.wav"));
    session.reset();

    const auto state = session.capture();
    const auto& t = state.tracks[2];
    CHECK (! session.hasContent());
    CHECK (near (state.bpm, 120.0));
    CHECK (t.sample == juce::File());
    CHECK (t.numSteps == 16 && t.stepMask == 0u);
    CHECK (! t.muted && ! state.tracks[4].soloed);
    CHECK (near (session.engine.getVolumeDb (2), 0.0) && near (session.engine.getPan (2), 0.0));
    CHECK (t.name.isEmpty());
    CHECK (near (t.pitchSemitones, 0.0) && t.filterType == sampler::FilterType::off);
    CHECK (! t.stretchOn);
}

static void testNamesAndLimits()
{
    SamplerSession session ({ false });
    CHECK (session.getDisplayName (3) == "Track 4");
    session.setTrackName (3, "  Hat ");
    CHECK (session.getDisplayName (3) == "Hat");
    session.setTrackName (3, "Track 4"); // the default typed back in
    CHECK (session.getLane (3).name.isEmpty());

    session.setPattern (3, sampler::NoteValue::quarter, 4, 0xffu);
    CHECK (session.getLane (3).stepMask == 0xfu); // steps past the end are dropped
    session.setBpm (1.0e6);
    CHECK (near (session.getBpm(), sampler::kMaxBpm));
}

static void testExportSnapshot()
{
    Scratch scratch;
    SamplerSession session ({ false });
    fillIn (session, scratch.makeWav ("snare.wav"));

    const auto pattern = session.capturePattern();
    const auto& t = pattern.tracks[2];
    CHECK (near (pattern.bpm, 92.5));
    CHECK (t.sample != nullptr && t.sample == session.engine.getSample (2));
    CHECK (t.numSteps == 5 && t.stepMask == 0b10101u);
    CHECK (t.muted && pattern.tracks[4].soloed);
    CHECK (near (t.volumeDb, -7.25) && near (t.pan, 0.3));
    CHECK (t.name == "Snare" && pattern.tracks[0].name == "Track 1");
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit; // loading samples needs a message thread

    testPlaysWithoutAWindow();
    testMuteAndSolo();
    testSaveAndOpen();
    testMissingSample();
    testReset();
    testNamesAndLimits();
    testExportSnapshot();

    if (failures == 0)
        std::printf ("All session tests passed\n");

    return failures == 0 ? 0 : 1;
}
