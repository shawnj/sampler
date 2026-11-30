// Save/load round trip for project folders.

#include "project/Project.h"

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

static juce::File makeFakeSample (const juce::File& dir, const juce::String& name)
{
    auto f = dir.getChildFile (name);
    f.replaceWithText ("not really audio, but the project only copies bytes");
    return f;
}

static void testRoundTrip()
{
    const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("sampler-project-test-" + juce::String (juce::Random::getSystemRandom().nextInt64()));
    scratch.createDirectory();

    const auto kick = makeFakeSample (scratch, "kick.wav");
    const auto loop = makeFakeSample (scratch, "loop.aif");

    ProjectState state;
    state.bpm = 97.5;
    state.tracks[0] = { kick, { 10.0, 2000.0, 10.0, 2000.0, false }, sampler::NoteValue::quarter, 4, 0b1011u, false };
    state.tracks[2] = { loop, { 0.0, 88200.0, 22050.0, 66150.0, true }, sampler::NoteValue::sixteenth, 32, 0x80000001u, true, -12.5f, 0.75f };
    state.tracks[3].volumeDb = sampler::kMinVolumeDb; // silent
    state.tracks[3].pan = -1.0f;
    state.tracks[2].pitchSemitones = -7.0f;
    state.tracks[2].pitchCents = 12.5f;
    state.tracks[2].filterType = sampler::FilterType::bandPass;
    state.tracks[2].filterCutoff = 2500.0f;
    state.tracks[2].filterResonance = 0.4f;
    state.tracks[3].pitchSemitones = 24.0f;
    state.tracks[3].filterType = sampler::FilterType::highPass;
    state.tracks[0].name = "Kick";
    state.tracks[2].name = "  Break\nloop  "; // cleaned on save: one line, trimmed

    const auto folder = project::withExtension (scratch.getChildFile ("My Beat"));
    CHECK (folder.getFileName() == "My Beat.sampler");
    CHECK (project::save (state, folder).isEmpty());

    // Samples were copied into the project.
    CHECK (folder.getChildFile ("project.json").existsAsFile());
    CHECK (folder.getChildFile ("samples").getNumberOfChildFiles (juce::File::findFiles) == 2);

    // Deleting the originals must not matter.
    kick.deleteFile();
    loop.deleteFile();

    ProjectState back;
    CHECK (project::load (folder, back).isEmpty());
    CHECK (juce::approximatelyEqual (back.bpm, 97.5));

    const auto& t0 = back.tracks[0];
    CHECK (t0.sample.existsAsFile());
    CHECK (t0.sample.isAChildOf (folder));
    CHECK (t0.sample.getFileName() == "kick.wav");
    CHECK (juce::approximatelyEqual (t0.region.start, 10.0));
    CHECK (juce::approximatelyEqual (t0.region.end, 2000.0));
    CHECK (! t0.region.loop);
    CHECK (t0.noteValue == sampler::NoteValue::quarter);
    CHECK (t0.numSteps == 4);
    CHECK (t0.stepMask == 0b1011u);
    CHECK (! t0.muted);
    CHECK (t0.name == "Kick");
    CHECK (back.tracks[1].name.isEmpty());
    CHECK (back.tracks[2].name == "Break loop");
    CHECK (juce::approximatelyEqual (t0.volumeDb, 0.0f));
    CHECK (juce::approximatelyEqual (t0.pan, 0.0f));

    CHECK (back.tracks[1].sample == juce::File());

    const auto& t2 = back.tracks[2];
    CHECK (t2.sample.existsAsFile());
    CHECK (t2.region.loop);
    CHECK (juce::approximatelyEqual (t2.region.loopStart, 22050.0));
    CHECK (juce::approximatelyEqual (t2.region.loopEnd, 66150.0));
    CHECK (t2.numSteps == 32);
    CHECK (t2.stepMask == 0x80000001u); // step 32 survives
    CHECK (t2.muted);
    CHECK (std::abs (t2.volumeDb - -12.5f) < 1e-4f);
    CHECK (std::abs (t2.pan - 0.75f) < 1e-4f);
    CHECK (juce::approximatelyEqual (back.tracks[3].volumeDb, sampler::kMinVolumeDb));
    CHECK (juce::approximatelyEqual (back.tracks[3].pan, -1.0f));

    // Pitch and filter.
    CHECK (juce::approximatelyEqual (t0.pitchSemitones, 0.0f));
    CHECK (juce::approximatelyEqual (t0.pitchCents, 0.0f));
    CHECK (t0.filterType == sampler::FilterType::off);
    CHECK (juce::approximatelyEqual (t2.pitchSemitones, -7.0f));
    CHECK (std::abs (t2.pitchCents - 12.5f) < 1e-4f);
    CHECK (t2.filterType == sampler::FilterType::bandPass);
    CHECK (std::abs (t2.filterCutoff - 2500.0f) < 1e-2f);
    CHECK (std::abs (t2.filterResonance - 0.4f) < 1e-4f);
    CHECK (juce::approximatelyEqual (back.tracks[3].pitchSemitones, 24.0f));
    CHECK (back.tracks[3].filterType == sampler::FilterType::highPass);
    CHECK (juce::approximatelyEqual (back.tracks[3].filterCutoff, sampler::kDefaultCutoffHz));

    // Saving again over itself does not duplicate samples already inside.
    CHECK (project::save (back, folder).isEmpty());
    CHECK (folder.getChildFile ("samples").getNumberOfChildFiles (juce::File::findFiles) == 2);

    // Save As to a new folder copies the samples there.
    const auto copy = scratch.getChildFile ("Copy.sampler");
    CHECK (project::save (back, copy).isEmpty());
    ProjectState fromCopy;
    CHECK (project::load (copy, fromCopy).isEmpty());
    CHECK (fromCopy.tracks[0].sample.isAChildOf (copy));

    scratch.deleteRecursively();
}

static void testErrors()
{
    ProjectState state;
    const auto scratch = juce::File::createTempFile ("");
    scratch.createDirectory();

    // Not a project.
    CHECK (project::load (scratch, state).isNotEmpty());

    // Missing sample is reported, not silently dropped.
    state.tracks[1].sample = scratch.getChildFile ("gone.wav");
    CHECK (project::save (state, scratch.getChildFile ("x.sampler")).contains ("missing"));

    // Corrupt JSON.
    const auto bad = scratch.getChildFile ("bad.sampler");
    bad.createDirectory();
    bad.getChildFile ("project.json").replaceWithText ("{ not json");
    CHECK (project::load (bad, state).isNotEmpty());

    // Values out of range are clamped.
    const auto odd = scratch.getChildFile ("odd.sampler");
    odd.createDirectory();
    odd.getChildFile ("project.json").replaceWithText (R"({"version":1,"bpm":9999,"tracks":[{"steps":500,"noteValue":3}]})");
    CHECK (project::load (odd, state).isEmpty());
    CHECK (juce::approximatelyEqual (state.bpm, 300.0));
    CHECK (state.tracks[0].numSteps == 32);
    CHECK (state.tracks[0].noteValue == sampler::NoteValue::sixteenth);

    // Projects saved before volume and pan existed load at 0 dB, centre.
    const auto old = scratch.getChildFile ("old.sampler");
    old.createDirectory();
    old.getChildFile ("project.json").replaceWithText (
        R"({"app":"Sampler","version":1,"bpm":120,"tracks":[{"steps":16,"noteValue":16,"pattern":"1111","muted":false}]})");
    state.tracks[0].volumeDb = -30.0f;
    state.tracks[0].pan = 0.5f;
    CHECK (project::load (old, state).isEmpty());
    CHECK (juce::approximatelyEqual (state.tracks[0].volumeDb, 0.0f));
    CHECK (juce::approximatelyEqual (state.tracks[0].pan, 0.0f));
    CHECK (juce::approximatelyEqual (state.tracks[1].volumeDb, 0.0f));
    CHECK (state.tracks[0].name.isEmpty()); // no name saved: shows "Track 1"
    CHECK (project::displayTrackName (0, state.tracks[0].name) == "Track 1");
    CHECK (project::displayTrackName (3, "Snare") == "Snare");

    // Names are limited in length.
    CHECK (project::cleanTrackName (juce::String::repeatedString ("x", 100)).length() == project::maxTrackNameLength);
    CHECK (project::cleanTrackName ("   ").isEmpty());

    // ...and with no pitch change and the filter off.
    state.tracks[0].pitchSemitones = 5.0f;
    state.tracks[0].filterType = sampler::FilterType::lowPass;
    state.tracks[0].filterCutoff = 300.0f;
    CHECK (project::load (old, state).isEmpty());
    CHECK (juce::approximatelyEqual (state.tracks[0].pitchSemitones, 0.0f));
    CHECK (juce::approximatelyEqual (state.tracks[0].pitchCents, 0.0f));
    CHECK (state.tracks[0].filterType == sampler::FilterType::off);
    CHECK (juce::approximatelyEqual (state.tracks[0].filterCutoff, sampler::kDefaultCutoffHz));
    CHECK (juce::approximatelyEqual (state.tracks[0].filterResonance, sampler::kDefaultResonance));

    // Out-of-range volume and pan are clamped.
    odd.getChildFile ("project.json").replaceWithText (R"({"version":1,"tracks":[{"volumeDb":40,"pan":-3}]})");
    CHECK (project::load (odd, state).isEmpty());
    CHECK (juce::approximatelyEqual (state.tracks[0].volumeDb, sampler::kMaxVolumeDb));
    CHECK (juce::approximatelyEqual (state.tracks[0].pan, -1.0f));

    // Out-of-range pitch and filter values are clamped; unknown filter types are off.
    odd.getChildFile ("project.json").replaceWithText (
        R"({"version":1,"tracks":[{"pitchSemitones":99,"pitchCents":-500,"filterType":"comb","filterCutoffHz":1,"filterResonance":7},)"
        R"({"pitchSemitones":-99,"filterType":"lowpass","filterCutoffHz":99999}]})");
    CHECK (project::load (odd, state).isEmpty());
    CHECK (juce::approximatelyEqual (state.tracks[0].pitchSemitones, 24.0f));
    CHECK (juce::approximatelyEqual (state.tracks[0].pitchCents, -100.0f));
    CHECK (state.tracks[0].filterType == sampler::FilterType::off);
    CHECK (juce::approximatelyEqual (state.tracks[0].filterCutoff, sampler::kMinCutoffHz));
    CHECK (juce::approximatelyEqual (state.tracks[0].filterResonance, 1.0f));
    CHECK (juce::approximatelyEqual (state.tracks[1].pitchSemitones, -24.0f));
    CHECK (state.tracks[1].filterType == sampler::FilterType::lowPass);
    CHECK (juce::approximatelyEqual (state.tracks[1].filterCutoff, sampler::kMaxCutoffHz));

    scratch.deleteRecursively();
}

int main()
{
    testRoundTrip();
    testErrors();

    if (failures == 0)
        std::printf ("All project tests passed\n");

    return failures == 0 ? 0 : 1;
}
