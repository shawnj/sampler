#include "session/SamplerSession.h"

SamplerSession::SamplerSession (Options o) : engine (o.backgroundStretching), options (o)
{
    setBpm (120.0);
    setMidiMap ({});
    for (int i = 0; i < sampler::kNumTracks; ++i)
        pushPattern (i);
}

void SamplerSession::setBpm (double newBpm)
{
    newBpm = sampler::clampBpm (newBpm);
    bpm = newBpm;
    sequencer.setBpm (newBpm);
    engine.setTempo (newBpm);
}

SamplerSession::Lane SamplerSession::getLane (int track) const
{
    const juce::ScopedLock sl (lock);
    const auto& stored = lanes[(size_t) track];
    return { stored.noteValue, stored.numSteps, stored.stepMask, isMuted (track), isSoloed (track),
             engine.getVolumeDb (track), engine.getPan (track), stored.name, stored.sampleFile };
}

void SamplerSession::setPlaying (bool shouldPlay)
{
    sequencer.setPlaying (shouldPlay);
    if (! shouldPlay)
        engine.stopAll();
}

void SamplerSession::setPattern (int track, sampler::NoteValue noteValue, int numSteps, uint32_t stepMask)
{
    const juce::ScopedLock sl (lock);
    auto& lane = lanes[(size_t) track];
    lane.noteValue = noteValue;
    lane.numSteps = sampler::clampSteps (numSteps);
    lane.stepMask = stepMask & sampler::lowBits (lane.numSteps);
    pushPattern (track);
}

void SamplerSession::pushPattern (int track)
{
    const auto& lane = lanes[(size_t) track];
    sequencer.setPattern (track, lane.stepMask, lane.numSteps, lane.noteValue);
}

void SamplerSession::setMuted (int track, bool shouldBeMuted)
{
    muted[(size_t) track] = shouldBeMuted;
    updateMuteSolo();
}

void SamplerSession::setSoloed (int track, bool shouldBeSoloed)
{
    soloed[(size_t) track] = shouldBeSoloed;
    updateMuteSolo();
}

bool SamplerSession::anySoloed() const
{
    for (const auto& s : soloed)
        if (s.load())
            return true;
    return false;
}

bool SamplerSession::isSilencedBySolo (int track) const
{
    return anySoloed() && ! isSoloed (track);
}

void SamplerSession::updateMuteSolo()
{
    const bool solo = anySoloed();

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        const bool silenced = ! sampler::isTrackAudible (isMuted (i), isSoloed (i), solo);
        sequencer.setMuted (i, silenced);
        engine.setSilenced (i, silenced); // cut what is ringing right away
    }
}

void SamplerSession::setMix (int track, float volumeDb, float pan)
{
    engine.setVolumeDb (track, volumeDb);
    engine.setPan (track, pan);
}

void SamplerSession::setTrackName (int track, const juce::String& name)
{
    const juce::ScopedLock sl (lock);
    lanes[(size_t) track].name = project::customTrackName (track, name);
}

juce::String SamplerSession::getDisplayName (int track) const
{
    const juce::ScopedLock sl (lock);
    return project::displayTrackName (track, lanes[(size_t) track].name);
}

juce::String SamplerSession::loadSample (int track, const juce::File& file)
{
    const juce::ScopedLock sl (lock);

    if (options.keepSampleFiles)
    {
        auto data = std::make_shared<juce::MemoryBlock>();
        if (! file.loadFileAsData (*data))
            return "Could not read " + file.getFileName() + ".";
        return loadSampleData (track, std::move (data), file);
    }

    const auto error = engine.loadFile (track, file);
    if (error.isEmpty())
        lanes[(size_t) track].sampleFile = file;
    return error;
}

juce::String SamplerSession::loadSampleData (int track, std::shared_ptr<const juce::MemoryBlock> data, const juce::File& file)
{
    const juce::ScopedLock sl (lock);
    const auto error = engine.loadFileData (track, std::move (data), file);
    if (error.isEmpty())
        lanes[(size_t) track].sampleFile = file;
    return error;
}

void SamplerSession::setSampleFile (int track, const juce::File& file)
{
    const juce::ScopedLock sl (lock);
    lanes[(size_t) track].sampleFile = file;
}

int64_t SamplerSession::getSampleFileBytes() const
{
    int64_t total = 0;
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (const auto sample = engine.getSample (i); sample != nullptr && sample->fileData != nullptr)
            total += (int64_t) sample->fileData->getSize();
    return total;
}

juce::File SamplerSession::getProjectFolder() const
{
    const juce::ScopedLock sl (lock);
    return projectFolder;
}

void SamplerSession::setProjectFolder (const juce::File& folder)
{
    const juce::ScopedLock sl (lock);
    projectFolder = folder;
}

sampler::MidiMap SamplerSession::getMidiMap() const
{
    sampler::MidiMap map;
    map.channel = midiChannel.load();
    for (int i = 0; i < sampler::kNumTracks; ++i)
        map.notes[(size_t) i] = midiNotes[(size_t) i].load();
    return map;
}

void SamplerSession::setMidiMap (const sampler::MidiMap& map)
{
    midiChannel = map.channel;
    for (int i = 0; i < sampler::kNumTracks; ++i)
        midiNotes[(size_t) i] = map.notes[(size_t) i];
}

bool SamplerSession::hasContent() const
{
    const juce::ScopedLock sl (lock);
    for (const auto& lane : lanes)
        if (lane.sampleFile != juce::File())
            return true;
    return false;
}

void SamplerSession::reset()
{
    const juce::ScopedLock sl (lock);
    setPlaying (false);

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        engine.clearTrack (i);
        engine.setPitch (i, 0.0f, 0.0f);
        engine.setFilter (i, sampler::FilterType::off, sampler::kDefaultCutoffHz, sampler::kDefaultResonance);
        engine.setEnvelope (i, {});

        lanes[(size_t) i] = {};
        muted[(size_t) i] = false;
        soloed[(size_t) i] = false;
        setMix (i, sampler::kDefaultVolumeDb, 0.0f);
        pushPattern (i);
    }

    updateMuteSolo();
    setBpm (120.0);
    projectFolder = juce::File();
    ++generation;
}

ProjectState SamplerSession::capture() const
{
    const juce::ScopedLock sl (lock);
    ProjectState state;
    state.bpm = bpm;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto& t = state.tracks[(size_t) i];
        const auto lane = getLane (i);

        if (const auto sample = engine.getSample (i); sample != nullptr)
        {
            t.sample = lane.sampleFile;
            t.sampleData = sample->fileData;
            t.region = engine.getRegion (i);
        }

        t.noteValue = lane.noteValue;
        t.numSteps = lane.numSteps;
        t.stepMask = lane.stepMask;
        t.muted = lane.muted;
        t.soloed = lane.soloed;
        t.volumeDb = lane.volumeDb;
        t.pan = lane.pan;
        t.pitchSemitones = engine.getPitchSemitones (i);
        t.pitchCents = engine.getPitchCents (i);
        t.filterType = engine.getFilterType (i);
        t.filterCutoff = engine.getFilterCutoff (i);
        t.filterResonance = engine.getFilterResonance (i);
        t.stretchOn = engine.isStretchOn (i);
        t.stretchBeats = engine.getStretchBeats (i);
        t.envelope = engine.getEnvelope (i);
        t.name = lane.name;
    }

    return state;
}

juce::StringArray SamplerSession::apply (const ProjectState& state)
{
    const juce::ScopedLock sl (lock);
    reset();
    juce::StringArray problems;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        const auto& t = state.tracks[(size_t) i];
        setPattern (i, t.noteValue, t.numSteps, t.stepMask);
        setMuted (i, t.muted);
        setSoloed (i, t.soloed);
        setMix (i, t.volumeDb, t.pan);
        setTrackName (i, t.name);
        engine.setPitch (i, t.pitchSemitones, t.pitchCents);
        engine.setFilter (i, t.filterType, t.filterCutoff, t.filterResonance);
        engine.setEnvelope (i, t.envelope);

        if (t.sample == juce::File())
            continue;

        if (const auto error = t.sampleData != nullptr ? loadSampleData (i, t.sampleData, t.sample) : loadSample (i, t.sample);
            error.isNotEmpty())
        {
            problems.add ("Track " + juce::String (i + 1) + ": " + error);
            continue;
        }

        engine.setRegion (i, t.region);
        engine.setLooping (i, t.region.loop);
        engine.setStretch (i, t.stretchOn, t.stretchBeats);
    }

    setBpm (state.bpm);
    ++generation;
    return problems;
}

exporter::Pattern SamplerSession::capturePattern() const
{
    const juce::ScopedLock sl (lock);
    exporter::Pattern p;
    p.bpm = bpm;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto& t = p.tracks[(size_t) i];
        const auto lane = getLane (i);

        // Samples are immutable once loaded, so sharing them with the worker is safe.
        t.sample = engine.getSample (i);
        t.region = engine.getRegion (i);
        t.volumeDb = lane.volumeDb;
        t.pan = lane.pan;
        t.pitchSemitones = engine.getPitchSemitones (i);
        t.pitchCents = engine.getPitchCents (i);
        t.filterType = engine.getFilterType (i);
        t.filterCutoff = engine.getFilterCutoff (i);
        t.filterResonance = engine.getFilterResonance (i);
        t.stretchOn = engine.isStretchOn (i);
        t.stretchBeats = engine.getStretchBeats (i);
        t.envelope = engine.getEnvelope (i);
        t.noteValue = lane.noteValue;
        t.numSteps = lane.numSteps;
        t.stepMask = lane.stepMask;
        t.muted = lane.muted;
        t.soloed = lane.soloed;
        t.name = getDisplayName (i);
    }

    return p;
}
