#include "Project.h"

namespace project
{
namespace
{
const juce::String jsonName { "project.json" };
const juce::String samplesFolderName { "samples" };

juce::var regionToVar (const sampler::Region& r)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("start", r.start);
    o->setProperty ("end", r.end);
    o->setProperty ("loopStart", r.loopStart);
    o->setProperty ("loopEnd", r.loopEnd);
    o->setProperty ("loop", r.loop);
    return juce::var (o);
}

sampler::Region varToRegion (const juce::var& v)
{
    sampler::Region r;
    r.start = v.getProperty ("start", 0.0);
    r.end = v.getProperty ("end", 0.0);
    r.loopStart = v.getProperty ("loopStart", 0.0);
    r.loopEnd = v.getProperty ("loopEnd", 0.0);
    r.loop = v.getProperty ("loop", false);
    return r;
}

// Filter types are saved by name so project.json stays readable.
juce::String filterTypeName (sampler::FilterType type)
{
    switch (type)
    {
        case sampler::FilterType::lowPass: return "lowpass";
        case sampler::FilterType::highPass: return "highpass";
        case sampler::FilterType::bandPass: return "bandpass";
        case sampler::FilterType::off: break;
    }
    return "off";
}

sampler::FilterType filterTypeFromName (const juce::String& name)
{
    if (name == "lowpass") return sampler::FilterType::lowPass;
    if (name == "highpass") return sampler::FilterType::highPass;
    if (name == "bandpass") return sampler::FilterType::bandPass;
    return sampler::FilterType::off;
}

sampler::NoteValue toNoteValue (int value)
{
    switch (value)
    {
        case 4: return sampler::NoteValue::quarter;
        case 8: return sampler::NoteValue::eighth;
        default: return sampler::NoteValue::sixteenth;
    }
}

// Copies a sample into the project's samples folder unless it is already
// there. Returns the path relative to the project folder.
juce::String storeSample (const TrackState& state, const juce::File& folder, int track, juce::String& error)
{
    const auto& sample = state.sample;
    const auto* data = state.sampleData.get();
    const auto samplesFolder = folder.getChildFile (samplesFolderName);

    if (sample.isAChildOf (samplesFolder) && (data == nullptr || sample.existsAsFile()))
        return sample.getRelativePathFrom (folder).replaceCharacter ('\\', '/');

    if (data == nullptr && ! sample.existsAsFile())
    {
        error = "Track " + juce::String (track + 1) + "'s sample is missing: " + sample.getFullPathName();
        return {};
    }

    samplesFolder.createDirectory();
    // Keep the original name; add a number only if two samples share one.
    const auto target = samplesFolder.getChildFile (sample.getFileName()).getNonexistentSibling();

    if (! (data != nullptr ? target.replaceWithData (data->getData(), data->getSize()) : sample.copyFileTo (target)))
    {
        error = "Could not copy " + sample.getFileName() + " into the project.";
        return {};
    }

    return target.getRelativePathFrom (folder).replaceCharacter ('\\', '/');
}
} // namespace

juce::String cleanTrackName (const juce::String& name)
{
    return name.replaceCharacters ("\r\n\t", "   ").trim().substring (0, maxTrackNameLength).trim();
}

juce::String displayTrackName (int track, const juce::String& name)
{
    return name.isNotEmpty() ? name : "Track " + juce::String (track + 1);
}

juce::String customTrackName (int track, const juce::String& name)
{
    const auto cleaned = cleanTrackName (name);
    return cleaned == displayTrackName (track, {}) ? juce::String() : cleaned;
}

juce::File withExtension (const juce::File& chosen)
{
    return chosen.hasFileExtension (extension) ? chosen : chosen.withFileExtension (extension);
}

juce::var toVar (const ProjectState& state, const SampleNames& sampleNames)
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("app", "Sampler");
    root->setProperty ("version", formatVersion);
    root->setProperty ("bpm", state.bpm);

    juce::Array<juce::var> tracks;
    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        const auto& t = state.tracks[(size_t) i];
        auto* o = new juce::DynamicObject();

        if (const auto& name = sampleNames[(size_t) i]; name.isNotEmpty())
            o->setProperty ("sample", name);

        o->setProperty ("region", regionToVar (t.region));
        o->setProperty ("noteValue", static_cast<int> (t.noteValue));
        o->setProperty ("steps", t.numSteps);
        o->setProperty ("pattern", juce::String::toHexString ((juce::int64) t.stepMask));
        o->setProperty ("muted", t.muted);
        o->setProperty ("soloed", t.soloed);
        o->setProperty ("volumeDb", t.volumeDb);
        o->setProperty ("pan", t.pan);
        o->setProperty ("pitchSemitones", t.pitchSemitones);
        o->setProperty ("pitchCents", t.pitchCents);
        o->setProperty ("filterType", filterTypeName (t.filterType));
        o->setProperty ("filterCutoffHz", t.filterCutoff);
        o->setProperty ("filterResonance", t.filterResonance);
        o->setProperty ("stretchToBpm", t.stretchOn);
        o->setProperty ("stretchBeats", t.stretchBeats);
        o->setProperty ("attackMs", t.envelope.attackMs);
        o->setProperty ("decayMs", t.envelope.decayMs);
        o->setProperty ("sustain", t.envelope.sustain);
        o->setProperty ("releaseMs", t.envelope.releaseMs);
        if (const auto name = cleanTrackName (t.name); name.isNotEmpty())
            o->setProperty ("name", name);
        tracks.add (juce::var (o));
    }
    root->setProperty ("tracks", tracks);
    return juce::var (root);
}

juce::String save (const ProjectState& state, const juce::File& folder)
{
    if (folder.existsAsFile())
        return folder.getFileName() + " is a file, not a project folder.";

    if (const auto result = folder.createDirectory(); result.failed())
        return "Could not create " + folder.getFullPathName() + ": " + result.getErrorMessage();

    SampleNames sampleNames;
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (const auto& t = state.tracks[(size_t) i]; t.sample != juce::File())
        {
            juce::String error;
            sampleNames[(size_t) i] = storeSample (t, folder, i, error);
            if (error.isNotEmpty())
                return error;
        }

    // Write to a temp file first so a failed save never leaves a half-written project.
    const auto json = folder.getChildFile (jsonName);
    juce::TemporaryFile temp (json);
    if (! temp.getFile().replaceWithText (juce::JSON::toString (toVar (state, sampleNames))) || ! temp.overwriteTargetFileWithTemporary())
        return "Could not write " + json.getFullPathName() + ".";

    return {};
}

juce::String load (const juce::File& folder, ProjectState& state)
{
    const auto json = folder.getChildFile (jsonName);
    if (! json.existsAsFile())
        return folder.getFileName() + " is not a Sampler project (no project.json).";

    juce::var root;
    if (const auto result = juce::JSON::parse (json.loadFileAsString(), root); result.failed())
        return "project.json could not be read: " + result.getErrorMessage();

    SampleNames sampleNames;
    if (const auto error = fromVar (root, state, sampleNames); error.isNotEmpty())
        return error;

    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (const auto& name = sampleNames[(size_t) i]; name.isNotEmpty())
            state.tracks[(size_t) i].sample = folder.getChildFile (name);

    return {};
}

juce::String fromVar (const juce::var& root, ProjectState& state, SampleNames& sampleNames)
{
    if ((int) root.getProperty ("version", 0) > formatVersion)
        return "This project was saved by a newer version of Sampler.";

    ProjectState loaded;
    SampleNames names;
    loaded.bpm = sampler::clampBpm ((double) root.getProperty ("bpm", 120.0));

    if (const auto* tracks = root.getProperty ("tracks", {}).getArray())
    {
        for (int i = 0; i < sampler::kNumTracks && i < tracks->size(); ++i)
        {
            const auto& v = tracks->getReference (i);
            auto& t = loaded.tracks[(size_t) i];

            names[(size_t) i] = v.getProperty ("sample", {}).toString();
            t.region = varToRegion (v.getProperty ("region", {}));
            t.noteValue = toNoteValue (v.getProperty ("noteValue", 16));
            t.numSteps = sampler::clampSteps (v.getProperty ("steps", 16));
            t.stepMask = (uint32_t) v.getProperty ("pattern", "0").toString().getHexValue64();
            t.muted = v.getProperty ("muted", false);
            t.soloed = v.getProperty ("soloed", false);
            t.volumeDb = sampler::clampVolumeDb ((float) v.getProperty ("volumeDb", sampler::kDefaultVolumeDb));
            t.pan = sampler::clampPan ((float) v.getProperty ("pan", 0.0f));
            t.pitchSemitones = sampler::clampSemitones ((float) v.getProperty ("pitchSemitones", 0.0f));
            t.pitchCents = sampler::clampCents ((float) v.getProperty ("pitchCents", 0.0f));
            t.filterType = filterTypeFromName (v.getProperty ("filterType", "off").toString());
            t.filterCutoff = sampler::clampCutoff ((float) v.getProperty ("filterCutoffHz", sampler::kDefaultCutoffHz));
            t.filterResonance = sampler::clampResonance ((float) v.getProperty ("filterResonance", sampler::kDefaultResonance));
            t.stretchOn = v.getProperty ("stretchToBpm", false);
            t.stretchBeats = sampler::clampStretchBeats ((double) v.getProperty ("stretchBeats", 4.0));
            t.name = cleanTrackName (v.getProperty ("name", {}).toString());
            t.envelope = sampler::clampEnvelope ({ (float) v.getProperty ("attackMs", sampler::kDefaultAttackMs),
                                                   (float) v.getProperty ("decayMs", sampler::kDefaultDecayMs),
                                                   (float) v.getProperty ("sustain", sampler::kDefaultSustain),
                                                   (float) v.getProperty ("releaseMs", sampler::kDefaultReleaseMs) });
        }
    }

    state = loaded;
    sampleNames = names;
    return {};
}
} // namespace project
