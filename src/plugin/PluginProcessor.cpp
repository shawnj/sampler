#include "PluginProcessor.h"

#include "PluginEditor.h"

namespace
{
constexpr int stateMagic = 0x534d504c; // "SMPL"
constexpr int stateVersion = 1;

// --- Parameter values as text ---

juce::String signedText (float v, int decimals, const char* unit)
{
    return (v > 0.0f ? "+" : "") + juce::String (v, decimals) + unit;
}

float plainNumber (const juce::String& text) { return text.trim().getFloatValue(); }

juce::String percentText (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
float percentValue (const juce::String& text) { return plainNumber (text) / 100.0f; }

juce::String timeText (float ms)
{
    return ms < 1000.0f ? juce::String (juce::roundToInt (ms)) + " ms" : juce::String (ms / 1000.0f, 2) + " s";
}

float timeValue (const juce::String& text)
{
    const bool seconds = text.trim().endsWithIgnoreCase ("s") && ! text.trim().endsWithIgnoreCase ("ms");
    return plainNumber (text) * (seconds ? 1000.0f : 1.0f);
}

juce::String frequencyText (float hz)
{
    return hz >= 1000.0f ? juce::String (hz / 1000.0f, 2) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz";
}

float frequencyValue (const juce::String& text) { return plainNumber (text) * (text.containsIgnoreCase ("k") ? 1000.0f : 1.0f); }

juce::String volumeText (float db) { return db <= sampler::kMinVolumeDb ? juce::String ("-inf dB") : signedText (db, 1, " dB"); }
float volumeValue (const juce::String& text) { return text.containsIgnoreCase ("inf") ? sampler::kMinVolumeDb : plainNumber (text); }

juce::String panText (float pan)
{
    const int amount = juce::roundToInt (std::abs (pan) * 100.0f);
    return amount == 0 ? juce::String ("C") : (pan < 0.0f ? "L" : "R") + juce::String (amount);
}

float panValue (const juce::String& text)
{
    const auto t = text.trim().toUpperCase();
    const float amount = t.retainCharacters ("0123456789.").getFloatValue() / 100.0f;
    return t.startsWith ("L") || t.startsWith ("-") ? -amount : amount;
}

juce::String switchText (float v) { return v >= 0.5f ? "On" : "Off"; }
float switchValue (const juce::String& text) { return text.trim().equalsIgnoreCase ("on") || plainNumber (text) >= 0.5f ? 1.0f : 0.0f; }

juce::NormalisableRange<float> skewed (float low, float high, float step, float centre)
{
    juce::NormalisableRange<float> range (low, high, step);
    range.setSkewForCentre (centre);
    return range;
}
} // namespace

SamplerProcessor::BusesProperties SamplerProcessor::makeBuses()
{
    auto buses = BusesProperties().withOutput ("Main", juce::AudioChannelSet::stereo(), true);
    for (int i = 0; i < sampler::kNumTracks; ++i)
        buses = buses.withOutput ("Track " + juce::String (i + 1), juce::AudioChannelSet::stereo(), false);
    return buses;
}

SamplerProcessor::SamplerProcessor() : AudioProcessor (makeBuses())
{
    addParameters();
    knownState = describeUnautomatedState();
}

// The ranges and steps match the knobs in the window. A parameter's id is
// stored in the host's projects, so ids must never change.
void SamplerProcessor::addParameters()
{
    using Range = juce::NormalisableRange<float>;
    auto& engine = session.engine;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        const auto number = juce::String (i + 1);
        auto group = std::make_unique<juce::AudioProcessorParameterGroup> ("track" + number, "Track " + number, "|");

        auto add = [&] (const char* id, const char* name, Range range, float initial, TrackParameter::Access access, bool isSwitch = false)
        {
            auto parameter = std::make_unique<TrackParameter> (juce::ParameterID { "t" + number + "_" + id, 1 },
                                                               "T" + number + " " + name, std::move (range), initial,
                                                               isSwitch, std::move (access));
            trackParameters.push_back (parameter.get());
            group->addChild (std::move (parameter));
        };

        add ("volume", "Volume", skewed (sampler::kMinVolumeDb, sampler::kMaxVolumeDb, 0.1f, -12.0f), sampler::kDefaultVolumeDb,
             { [&engine, i] { return engine.getVolumeDb (i); }, [&engine, i] (float v) { engine.setVolumeDb (i, v); }, volumeText, volumeValue });
        add ("pan", "Pan", Range (-1.0f, 1.0f, 0.01f), 0.0f,
             { [&engine, i] { return engine.getPan (i); }, [&engine, i] (float v) { engine.setPan (i, v); }, panText, panValue });
        add ("mute", "Mute", Range (0.0f, 1.0f, 1.0f), 0.0f,
             { [this, i] { return session.isMuted (i) ? 1.0f : 0.0f; }, [this, i] (float v) { session.setMuted (i, v >= 0.5f); }, switchText, switchValue }, true);
        add ("solo", "Solo", Range (0.0f, 1.0f, 1.0f), 0.0f,
             { [this, i] { return session.isSoloed (i) ? 1.0f : 0.0f; }, [this, i] (float v) { session.setSoloed (i, v >= 0.5f); }, switchText, switchValue }, true);

        const auto semitones = (float) sampler::kMaxPitchSemitones, cents = (float) sampler::kMaxPitchCents;
        add ("pitch", "Pitch", Range (-semitones, semitones, 1.0f), 0.0f,
             { [&engine, i] { return engine.getPitchSemitones (i); },
               [&engine, i] (float v) { engine.setPitch (i, v, engine.getPitchCents (i)); },
               [] (float v) { return signedText (v, 0, " st"); }, plainNumber });
        add ("fine", "Fine", Range (-cents, cents, 1.0f), 0.0f,
             { [&engine, i] { return engine.getPitchCents (i); },
               [&engine, i] (float v) { engine.setPitch (i, engine.getPitchSemitones (i), v); },
               [] (float v) { return signedText (v, 0, " ct"); }, plainNumber });

        // Each octave gets the same travel.
        const Range cutoff ((float) sampler::kMinCutoffHz, (float) sampler::kMaxCutoffHz,
                            [] (float lo, float hi, float p) { return lo * std::pow (hi / lo, p); },
                            [] (float lo, float hi, float v) { return std::log (v / lo) / std::log (hi / lo); },
                            [] (float lo, float hi, float v) { return juce::jlimit (lo, hi, v); });
        add ("cutoff", "Cutoff", cutoff, sampler::kDefaultCutoffHz,
             { [&engine, i] { return engine.getFilterCutoff (i); },
               [&engine, i] (float v) { engine.setFilter (i, engine.getFilterType (i), v, engine.getFilterResonance (i)); },
               frequencyText, frequencyValue });
        add ("resonance", "Resonance", Range (0.0f, 1.0f, 0.01f), sampler::kDefaultResonance,
             { [&engine, i] { return engine.getFilterResonance (i); },
               [&engine, i] (float v) { engine.setFilter (i, engine.getFilterType (i), engine.getFilterCutoff (i), v); },
               percentText, percentValue });

        auto envelope = [&engine, i] (float sampler::EnvelopeSettings::* field, auto toText, auto fromText)
        {
            return TrackParameter::Access { [&engine, i, field] { return engine.getEnvelope (i).*field; },
                                            [&engine, i, field] (float v)
                                            {
                                                auto e = engine.getEnvelope (i);
                                                e.*field = v;
                                                engine.setEnvelope (i, e);
                                            },
                                            toText, fromText };
        };
        const auto time = skewed (0.0f, (float) sampler::kMaxEnvelopeMs, 1.0f, 300.0f);
        add ("attack", "Attack", time, sampler::kDefaultAttackMs, envelope (&sampler::EnvelopeSettings::attackMs, timeText, timeValue));
        add ("decay", "Decay", time, sampler::kDefaultDecayMs, envelope (&sampler::EnvelopeSettings::decayMs, timeText, timeValue));
        add ("sustain", "Sustain", Range (0.0f, 1.0f, 0.01f), sampler::kDefaultSustain,
             envelope (&sampler::EnvelopeSettings::sustain, percentText, percentValue));
        add ("release", "Release", time, sampler::kDefaultReleaseMs, envelope (&sampler::EnvelopeSettings::releaseMs, timeText, timeValue));

        addParameterGroup (std::move (group));
    }
}

// ---------------------------------------------------------------------------
// Audio thread

bool SamplerProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (! layouts.inputBuses.isEmpty() || layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    for (int bus = 1; bus < layouts.outputBuses.size(); ++bus)
        if (const auto& set = layouts.outputBuses.getReference (bus); ! set.isDisabled() && set != juce::AudioChannelSet::stereo())
            return false;
    return true;
}

void SamplerProcessor::prepareToPlay (double sampleRate, int)
{
    session.engine.prepare (sampleRate);
    wasPlaying = false;
}

sampler::HostPosition SamplerProcessor::readHostPosition()
{
    sampler::HostPosition host;
    host.bpm = session.getBpm();

    const auto* hostClock = getPlayHead();
    const auto position = hostClock != nullptr ? hostClock->getPosition() : juce::Optional<juce::AudioPlayHead::PositionInfo>();
    if (! position.hasValue())
        return host; // not playing

    host.playing = position->getIsPlaying();
    if (const auto bpm = position->getBpm(); bpm.hasValue() && *bpm > 0.0)
        host.bpm = *bpm;

    if (const auto beat = position->getPpqPosition(); beat.hasValue())
        host.beat = *beat;
    else if (const auto seconds = position->getTimeInSeconds(); seconds.hasValue())
        host.beat = *seconds * host.bpm / 60.0;
    else
        host.playing = false; // nowhere to play from

    if (const auto loop = position->getLoopPoints(); loop.hasValue() && position->getIsLooping())
    {
        host.looping = true;
        host.loopStart = loop->ppqStart;
        host.loopEnd = loop->ppqEnd;
    }
    return host;
}

int SamplerProcessor::addMidi (const juce::MidiBuffer& midi, Events& events, int count, int numFrames)
{
    const auto map = session.getMidiMap();

    for (const auto metadata : midi)
    {
        const auto message = metadata.getMessage();
        if (message.isAllNotesOff() || message.isAllSoundOff())
        {
            session.engine.stopAll();
            continue;
        }

        if (! message.isNoteOnOrOff())
            continue;

        const int track = map.trackForNote (message.getNoteNumber(), message.getChannel());
        if (track < 0)
            continue;

        if (message.isNoteOn())
            session.noteHit (track);

        const int offset = juce::jlimit (0, numFrames - 1, metadata.samplePosition);
        count = sampler::insertEvent (events.data(), count, (int) events.size(),
                                      { offset, track, -1, message.getFloatVelocity(), message.isNoteOff() });
    }
    return count;
}

void SamplerProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    const juce::ScopedNoDenormals noDenormals;
    const int numFrames = buffer.getNumSamples();
    buffer.clear();
    if (numFrames == 0)
        return;

    const auto host = readHostPosition();
    if (juce::approximatelyEqual (host.bpm, session.getBpm()) == false)
        session.setBpm (host.bpm);
    session.updateMuteSolo();

    if (wasPlaying && ! host.playing)
        session.engine.stopAll();
    wasPlaying = host.playing;

    Events events;
    int count = session.sequencer.advanceWithHost (host, getSampleRate(), numFrames, events.data(), (int) events.size());
    count = addMidi (midi, events, count, numFrames);

    SamplerEngine::TrackOuts trackOuts;
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (hasOwnOutput (i) && i + 1 < getBusCount (false))
            if (auto own = getBusBuffer (buffer, false, i + 1); own.getNumChannels() == 2)
                trackOuts[(size_t) i] = { own.getWritePointer (0), own.getWritePointer (1) };

    auto main = getBusBuffer (buffer, false, 0);
    session.engine.setOfflineRendering (isNonRealtime());
    session.engine.render (main.getArrayOfWritePointers(), main.getNumChannels(), numFrames, events.data(), count, &trackOuts);
}

// ---------------------------------------------------------------------------
// Saving in the host's project
//
// Two ints (magic and version), the settings as JSON, then for each track the
// size of its sample file and the file itself.

juce::var SamplerProcessor::stateToVar (const ProjectState& state) const
{
    project::SampleNames names;
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (const auto& t = state.tracks[(size_t) i]; t.sample != juce::File())
            names[(size_t) i] = t.sample.getFileName();

    const auto map = session.getMidiMap();
    juce::Array<juce::var> notes, outputs;
    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        notes.add (map.notes[(size_t) i]);
        outputs.add (hasOwnOutput (i));
    }

    auto* root = new juce::DynamicObject();
    root->setProperty ("project", project::toVar (state, names));
    root->setProperty ("patternOn", session.sequencer.isPatternOn());
    root->setProperty ("midiChannel", map.channel);
    root->setProperty ("midiNotes", notes);
    root->setProperty ("ownOutputs", outputs);
    return juce::var (root);
}

void SamplerProcessor::getStateInformation (juce::MemoryBlock& destination)
{
    const auto state = session.capture();
    const auto root = stateToVar (state);
    root.getDynamicObject()->setProperty ("editorWidth", editorWidth.load());

    juce::MemoryOutputStream out (destination, false);
    out.writeInt (stateMagic);
    out.writeInt (stateVersion);
    out.writeString (juce::JSON::toString (root, true));

    for (const auto& t : state.tracks)
    {
        const bool hasData = t.sample != juce::File() && t.sampleData != nullptr;
        out.writeInt64 (hasData ? (juce::int64) t.sampleData->getSize() : 0);
        if (hasData)
            out.write (t.sampleData->getData(), t.sampleData->getSize());
    }
}

void SamplerProcessor::setStateInformation (const void* data, int size)
{
    juce::MemoryInputStream in (data, (size_t) juce::jmax (0, size), false);
    if (in.readInt() != stateMagic || in.readInt() > stateVersion)
        return; // not ours, or from a newer version

    juce::var root;
    ProjectState state;
    project::SampleNames names;
    if (juce::JSON::parse (in.readString(), root).failed() || ! root["project"].isObject()
        || project::fromVar (root["project"], state, names).isNotEmpty())
        return;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        const auto bytes = in.readInt64();
        if (bytes <= 0)
            continue;
        if (bytes > in.getNumBytesRemaining())
            break; // cut short

        auto file = std::make_shared<juce::MemoryBlock>();
        in.readIntoMemoryBlock (*file, (ssize_t) bytes);

        // Only the name matters: the audio comes from the bytes.
        const auto name = juce::File::createLegalFileName (names[(size_t) i]);
        auto& t = state.tracks[(size_t) i];
        t.sample = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name.isNotEmpty() ? name : "Sample.wav");
        t.sampleData = std::move (file);
    }

    restoring = true;
    session.apply (state);
    session.sequencer.setPatternOn (root.getProperty ("patternOn", true));

    sampler::MidiMap map;
    map.channel = juce::jlimit (0, 16, (int) root.getProperty ("midiChannel", 0));
    const auto notes = root["midiNotes"], outputs = root["ownOutputs"];
    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        if (i < notes.size())
            map.notes[(size_t) i] = juce::jlimit (0, 127, (int) notes[i]);
        setOwnOutput (i, i < outputs.size() && (bool) outputs[i]);
    }
    session.setMidiMap (map);
    editorWidth = (int) root.getProperty ("editorWidth", 0);

    // The host reads the restored values itself.
    for (auto* parameter : trackParameters)
        parameter->markAsKnown();
    restored = true;
    restoring = false;
}

// ---------------------------------------------------------------------------
// Message thread

// Everything the host cannot see as a parameter, to notice when it changes.
juce::String SamplerProcessor::describeUnautomatedState() const
{
    auto state = session.capture();
    state.bpm = 120.0; // the host's
    for (auto& t : state.tracks)
    {
        const TrackState defaults;
        t.volumeDb = defaults.volumeDb;
        t.pan = defaults.pan;
        t.muted = defaults.muted;
        t.soloed = defaults.soloed;
        t.pitchSemitones = defaults.pitchSemitones;
        t.pitchCents = defaults.pitchCents;
        t.filterCutoff = defaults.filterCutoff;
        t.filterResonance = defaults.filterResonance;
        t.envelope = defaults.envelope;
    }
    return juce::JSON::toString (stateToVar (state), true);
}

void SamplerProcessor::tellHostAboutEdits (bool closing)
{
    if (restoring.load())
        return; // look again next time

    const bool mouseIsDown = ! closing && juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown();
    for (auto* parameter : trackParameters)
        parameter->tellHost (mouseIsDown);

    // Steps, markers, samples and names: a few times a second is enough.
    if (mouseIsDown || (! closing && ++ticksSinceStateCheck < 10))
        return;
    ticksSinceStateCheck = 0;

    const bool wasRestored = restored.exchange (false); // the host knows about that
    if (auto now = describeUnautomatedState(); now != knownState)
    {
        knownState = std::move (now);
        if (wasRestored)
            return;
        updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
    }
}

juce::AudioProcessorEditor* SamplerProcessor::createEditor()
{
    return new SamplerEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SamplerProcessor();
}
