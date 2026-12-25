#include "session/SamplerSession.h"

SamplerSession::SamplerSession (bool backgroundStretching) : engine (backgroundStretching)
{
    setBpm (bpm);
    for (int i = 0; i < sampler::kNumTracks; ++i)
        pushPattern (i);
}

void SamplerSession::setBpm (double newBpm)
{
    bpm = sampler::clampBpm (newBpm);
    sequencer.setBpm (bpm);
    engine.setTempo (bpm);
}

void SamplerSession::setPlaying (bool shouldPlay)
{
    sequencer.setPlaying (shouldPlay);
    if (! shouldPlay)
        engine.stopAll();
}

void SamplerSession::setPattern (int track, sampler::NoteValue noteValue, int numSteps, uint32_t stepMask)
{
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

void SamplerSession::setMuted (int track, bool muted)
{
    lanes[(size_t) track].muted = muted;
    updateMuteSolo();
}

void SamplerSession::setSoloed (int track, bool soloed)
{
    lanes[(size_t) track].soloed = soloed;
    updateMuteSolo();
}

bool SamplerSession::anySoloed() const
{
    for (const auto& lane : lanes)
        if (lane.soloed)
            return true;
    return false;
}

bool SamplerSession::isSilencedBySolo (int track) const
{
    return anySoloed() && ! lanes[(size_t) track].soloed;
}

// Works out which lanes the sequencer plays from every lane's mute and solo.
void SamplerSession::updateMuteSolo()
{
    const bool solo = anySoloed();

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        const auto& lane = lanes[(size_t) i];
        const bool silenced = ! sampler::isTrackAudible (lane.muted, lane.soloed, solo);
        sequencer.setMuted (i, silenced);
        engine.setSilenced (i, silenced); // cut what is ringing right away
    }
}

void SamplerSession::setMix (int track, float volumeDb, float pan)
{
    auto& lane = lanes[(size_t) track];
    lane.volumeDb = sampler::clampVolumeDb (volumeDb);
    lane.pan = sampler::clampPan (pan);
    engine.setVolumeDb (track, lane.volumeDb);
    engine.setPan (track, lane.pan);
}

void SamplerSession::setTrackName (int track, const juce::String& name)
{
    lanes[(size_t) track].name = project::customTrackName (track, name);
}

juce::String SamplerSession::getDisplayName (int track) const
{
    return project::displayTrackName (track, lanes[(size_t) track].name);
}

juce::String SamplerSession::loadSample (int track, const juce::File& file)
{
    const auto error = engine.loadFile (track, file);
    if (error.isEmpty())
        lanes[(size_t) track].sampleFile = file;
    return error;
}

bool SamplerSession::hasContent() const
{
    for (const auto& lane : lanes)
        if (lane.sampleFile != juce::File())
            return true;
    return false;
}

void SamplerSession::reset()
{
    setPlaying (false);

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        engine.clearTrack (i);
        engine.setPitch (i, 0.0f, 0.0f);
        engine.setFilter (i, sampler::FilterType::off, sampler::kDefaultCutoffHz, sampler::kDefaultResonance);
        engine.setEnvelope (i, {});

        lanes[(size_t) i] = {};
        setMix (i, sampler::kDefaultVolumeDb, 0.0f);
        pushPattern (i);
    }

    updateMuteSolo();
    setBpm (120.0);
}

ProjectState SamplerSession::capture() const
{
    ProjectState state;
    state.bpm = bpm;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto& t = state.tracks[(size_t) i];
        const auto& lane = lanes[(size_t) i];

        if (engine.getSample (i) != nullptr)
        {
            t.sample = lane.sampleFile;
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

        if (const auto error = loadSample (i, t.sample); error.isNotEmpty())
        {
            problems.add ("Track " + juce::String (i + 1) + ": " + error);
            continue;
        }

        engine.setRegion (i, t.region);
        engine.setLooping (i, t.region.loop);
        engine.setStretch (i, t.stretchOn, t.stretchBeats);
    }

    setBpm (state.bpm);
    return problems;
}

exporter::Pattern SamplerSession::capturePattern() const
{
    exporter::Pattern p;
    p.bpm = bpm;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto& t = p.tracks[(size_t) i];
        const auto& lane = lanes[(size_t) i];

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
