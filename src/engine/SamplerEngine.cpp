#include "SamplerEngine.h"

#include <juce_events/juce_events.h>

// Renders Stretch to BPM copies off the audio and message threads. Requests
// coalesce: each wake-up handles every track flagged since the last one, with
// the settings as they are then, so dragging a marker never queues up work.
class SamplerEngine::StretchWorker final : private juce::Thread
{
public:
    explicit StretchWorker (SamplerEngine& e) : juce::Thread ("Stretch to BPM"), engine (e)
    {
        startThread (juce::Thread::Priority::background);
    }

    ~StretchWorker() override
    {
        signalThreadShouldExit();
        wake.signal();
        stopThread (10000);
    }

    void request (int track)
    {
        dirty.fetch_or (1u << (unsigned) track);
        wake.signal();
    }

    bool isPending (int track) const { return (dirty.load() & (1u << (unsigned) track)) != 0 || busy.load() == track; }

private:
    void run() override
    {
        while (! threadShouldExit())
        {
            wake.wait (-1);

            for (auto bits = dirty.exchange (0); bits != 0 && ! threadShouldExit(); bits = dirty.exchange (0))
                for (int i = 0; i < sampler::kNumTracks && ! threadShouldExit(); ++i)
                    if ((bits & (1u << (unsigned) i)) != 0)
                    {
                        busy = i;
                        engine.updateStretch (i);
                        busy = -1;
                    }
        }
    }

    SamplerEngine& engine;
    juce::WaitableEvent wake;
    std::atomic<uint32_t> dirty { 0 };
    std::atomic<int> busy { -1 };
};

SamplerEngine::SamplerEngine (bool backgroundStretching)
{
    formatManager.registerBasicFormats(); // WAV, AIFF (and FLAC/Ogg where built)

    for (auto& v : pendingVelocity)
        v.store (1.0f);

    if (backgroundStretching)
        worker = std::make_unique<StretchWorker> (*this);
}

SamplerEngine::~SamplerEngine()
{
    worker.reset(); // stop it before the tracks it reads go away
}

juce::String SamplerEngine::loadFile (int track, const juce::File& file)
{
    return loadFrom (track, std::unique_ptr<juce::AudioFormatReader> (formatManager.createReaderFor (file)), file, nullptr);
}

juce::String SamplerEngine::loadFileData (int track, std::shared_ptr<const juce::MemoryBlock> data, const juce::File& file)
{
    std::unique_ptr<juce::AudioFormatReader> reader (
        formatManager.createReaderFor (std::make_unique<juce::MemoryInputStream> (*data, false)));
    return loadFrom (track, std::move (reader), file, std::move (data));
}

juce::String SamplerEngine::loadFrom (int track, std::unique_ptr<juce::AudioFormatReader> reader, const juce::File& file,
                                      std::shared_ptr<const juce::MemoryBlock> fileData)
{
    const auto ext = file.getFileExtension().toLowerCase();
    if (ext != ".wav" && ext != ".aif" && ext != ".aiff")
        return "Only WAV and AIFF files can be loaded.";

    if (reader == nullptr)
        return "Could not read " + file.getFileName() + ". It may be damaged or in an unsupported format.";

    if (reader->lengthInSamples <= 0)
        return file.getFileName() + " is empty.";

    if (reader->lengthInSamples > maxFileFrames)
        return file.getFileName() + " is longer than 10 minutes.";

    auto data = std::make_shared<SampleData>();
    const int channels = juce::jlimit (1, 2, (int) reader->numChannels);
    const int length = (int) reader->lengthInSamples;

    data->buffer.setSize (channels, length);
    data->sampleRate = reader->sampleRate > 0 ? reader->sampleRate : 44100.0;
    data->file = file;
    data->fileData = std::move (fileData);

    if (! reader->read (&data->buffer, 0, length, 0, true, channels > 1))
        return "Could not read the audio in " + file.getFileName() + ".";

    setSample (track, std::move (data));
    return {};
}

void SamplerEngine::setSample (int track, std::shared_ptr<const SampleData> sample)
{
    if (track < 0 || track >= sampler::kNumTracks)
        return;

    const double length = sample != nullptr ? (double) sample->getLength() : 0.0;
    std::shared_ptr<const SampleData> old;
    std::shared_ptr<const StretchedSample> oldStretched;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        auto& t = tracks[(size_t) track];
        old = std::move (t.sample);
        oldStretched = std::move (t.stretched);
        t.stretchOn = false;
        t.sample = std::move (sample);
        t.voice.kill();
        t.start = 0.0;
        t.end = length;
        t.loopStart = 0.0;
        t.loopEnd = length;
        t.playPosition = -1.0;
    }
    // `old` and `oldStretched` are released here, never on the audio thread.
}

void SamplerEngine::clearTrack (int track)
{
    std::shared_ptr<const SampleData> old;
    std::shared_ptr<const StretchedSample> oldStretched;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        auto& t = tracks[(size_t) track];
        old = std::move (t.sample);
        oldStretched = std::move (t.stretched);
        t.stretchOn = false;
        t.voice.kill();
        t.loop = false;
        t.playPosition = -1.0;
    }
}

std::shared_ptr<const SampleData> SamplerEngine::getSample (int track) const
{
    const juce::SpinLock::ScopedLockType sl (lock);
    return tracks[(size_t) track].sample;
}

sampler::Region SamplerEngine::getRegion (int track) const
{
    const auto& t = tracks[(size_t) track];
    return { t.start.load(), t.end.load(), t.loopStart.load(), t.loopEnd.load(), t.loop.load() };
}

void SamplerEngine::setRegion (int track, sampler::Region region)
{
    const auto sample = getSample (track);
    if (sample == nullptr)
        return;

    region = sampler::normaliseRegion (region, (double) sample->getLength());

    auto& t = tracks[(size_t) track];
    t.start = region.start;
    t.end = region.end;
    t.loopStart = region.loopStart;
    t.loopEnd = region.loopEnd;

    if (stretchAffectedBy (track))
        requestStretch (track);
}

void SamplerEngine::setLooping (int track, bool shouldLoop)
{
    tracks[(size_t) track].loop = shouldLoop;

    // The span that lasts the set beats changes between loop and one-shot.
    if (stretchAffectedBy (track))
        requestStretch (track);
}

void SamplerEngine::setVolumeDb (int track, float db)
{
    if (track >= 0 && track < sampler::kNumTracks)
        tracks[(size_t) track].volumeDb = sampler::clampVolumeDb (db);
}

void SamplerEngine::setPan (int track, float pan)
{
    if (track >= 0 && track < sampler::kNumTracks)
        tracks[(size_t) track].pan = sampler::clampPan (pan);
}

void SamplerEngine::setPitch (int track, float semitones, float cents)
{
    if (track < 0 || track >= sampler::kNumTracks)
        return;

    auto& t = tracks[(size_t) track];
    t.pitchSemitones = sampler::clampSemitones (semitones);
    t.pitchCents = sampler::clampCents (cents);

    // Stretched audio absorbs the pitch change's change of length.
    if (stretchAffectedBy (track))
        requestStretch (track);
}

void SamplerEngine::setStretch (int track, bool on, double beats)
{
    if (track < 0 || track >= sampler::kNumTracks)
        return;

    auto& t = tracks[(size_t) track];
    t.stretchBeats = sampler::clampStretchBeats (beats);
    t.stretchOn = on;
    requestStretch (track);
}

void SamplerEngine::setTempo (double bpm)
{
    bpm = sampler::clampBpm (bpm);
    if (juce::approximatelyEqual (tempo.exchange (bpm), bpm))
        return; // hosts report their tempo on every block

    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (stretchAffectedBy (i))
            requestStretch (i);
}

void SamplerEngine::requestStretch (int track)
{
    if (worker != nullptr)
        worker->request (track);
}

namespace
{
// What a track's stretch should be, from its settings now.
struct StretchPlan
{
    double from = 0.0, count = 0.0, factor = 1.0;
};

StretchPlan planStretch (const SampleData& sample, const sampler::Region& region, double beats, double bpm, double pitchRatio)
{
    StretchPlan plan;
    plan.from = std::floor (region.start);
    plan.count = std::ceil (region.end) - plan.from;
    plan.factor = sampler::stretchFactor (sampler::stretchSpanFrames (region), sample.sampleRate, beats, bpm, pitchRatio);
    return plan;
}

bool matches (const StretchedSample& s, const StretchPlan& plan) noexcept
{
    return juce::approximatelyEqual (s.sourceStart, plan.from)
        && juce::approximatelyEqual (s.sourceCount, plan.count)
        && std::abs (s.factor - plan.factor) < 1e-9;
}
} // namespace

bool SamplerEngine::isStretchReady (int track) const
{
    if (track < 0 || track >= sampler::kNumTracks)
        return false;

    const auto& t = tracks[(size_t) track];
    if (! t.stretchOn.load() || (worker != nullptr && worker->isPending (track)))
        return false;

    std::shared_ptr<const SampleData> sample;
    std::shared_ptr<const StretchedSample> stretched;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        sample = t.sample;
        stretched = t.stretched;
    }
    return sample != nullptr && stretched != nullptr && stretched->source == sample;
}

void SamplerEngine::updateStretch (int track)
{
    if (track < 0 || track >= sampler::kNumTracks)
        return;

    const juce::ScopedLock oneAtATime (stretchLock);
    auto& t = tracks[(size_t) track];
    std::shared_ptr<const SampleData> sample;
    std::shared_ptr<const StretchedSample> current;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        sample = t.sample;
        current = t.stretched;
    }

    std::shared_ptr<const StretchedSample> next;

    if (sample != nullptr && t.stretchOn.load())
    {
        const auto plan = planStretch (*sample, getRegion (track), t.stretchBeats.load(), tempo.load(),
                                       sampler::pitchRatio (t.pitchSemitones.load(), t.pitchCents.load()));

        if (current != nullptr && current->source == sample && matches (*current, plan))
            return; // already up to date

        const auto from = (int64_t) plan.from;
        const auto count = juce::jmin ((int64_t) plan.count, sample->getLength() - from);
        if (count <= 0)
            return;

        auto channels = sampler::timeStretch (sample->buffer.getArrayOfReadPointers(), sample->buffer.getNumChannels(),
                                              from, count, plan.factor, sample->sampleRate);
        if (channels.empty())
            return;

        auto s = std::make_shared<StretchedSample>();
        s->source = sample;
        s->sourceStart = plan.from;
        s->sourceCount = plan.count;
        s->factor = plan.factor;
        const auto outLength = (int) channels.front().size();
        s->scale = (double) outLength / (double) count;
        s->buffer.setSize ((int) channels.size(), outLength);
        for (int ch = 0; ch < (int) channels.size(); ++ch)
            s->buffer.copyFrom (ch, 0, channels[(size_t) ch].data(), outLength);
        next = std::move (s);
    }

    {
        const juce::SpinLock::ScopedLockType sl (lock);
        if (t.sample != sample)
            return; // the sample changed meanwhile; a new request follows
        std::swap (t.stretched, next);
    }
    // The previous stretch (now in `next`) is released here, off the audio thread.
}

void SamplerEngine::setFilter (int track, sampler::FilterType type, float cutoffHz, float resonance)
{
    if (track < 0 || track >= sampler::kNumTracks)
        return;

    auto& t = tracks[(size_t) track];
    t.filterType = (int) sampler::toFilterType ((int) type);
    t.filterCutoff = sampler::clampCutoff (cutoffHz);
    t.filterResonance = sampler::clampResonance (resonance);
}

sampler::EnvelopeSettings SamplerEngine::getEnvelope (int track) const
{
    if (track < 0 || track >= sampler::kNumTracks)
        return {};

    const auto& t = tracks[(size_t) track];
    return { t.attackMs.load(), t.decayMs.load(), t.sustain.load(), t.releaseMs.load() };
}

void SamplerEngine::setEnvelope (int track, sampler::EnvelopeSettings envelope)
{
    if (track < 0 || track >= sampler::kNumTracks)
        return;

    envelope = sampler::clampEnvelope (envelope);
    auto& t = tracks[(size_t) track];
    t.attackMs = envelope.attackMs;
    t.decayMs = envelope.decayMs;
    t.sustain = envelope.sustain;
    t.releaseMs = envelope.releaseMs;
}

void SamplerEngine::trigger (int track, float velocity)
{
    if (track < 0 || track >= sampler::kNumTracks)
        return;

    pendingVelocity[(size_t) track].store (juce::jlimit (0.0f, 1.0f, velocity));
    pendingTriggers.fetch_or (1u << (unsigned) track);
}

void SamplerEngine::release (int track)
{
    if (track >= 0 && track < sampler::kNumTracks)
        pendingReleases.fetch_or (1u << (unsigned) track);
}

void SamplerEngine::setSilenced (int track, bool silenced)
{
    if (track >= 0 && track < sampler::kNumTracks)
        tracks[(size_t) track].silenced.store (silenced);
}

void SamplerEngine::stopAll()
{
    pendingStopAll.store (1);
}

void SamplerEngine::prepare (double outputSampleRate)
{
    outputRate.store (outputSampleRate > 0 ? outputSampleRate : 44100.0);

    // Called before the audio callback starts, so touching the ramps is safe.
    for (auto& t : tracks)
    {
        t.mix.setTarget (sampler::trackGains (t.volumeDb.load(), t.pan.load()));
        t.mix.prepare (outputRate.load());
        t.filter.setParameters ((sampler::FilterType) t.filterType.load(), t.filterCutoff.load(), t.filterResonance.load());
        t.filter.prepare (outputRate.load());
    }
}

namespace
{
// Velocity curve: gentle square law, so soft hits are still audible.
float velocityGain (float v) noexcept { return v * v * 0.5f + v * 0.5f; }
} // namespace

void SamplerEngine::render (float* const* outputs, int numOutputs, int numFrames,
                            const sampler::StepEvent* events, int numEvents, const TrackOuts* trackOuts)
{
    if (offlineRendering)
    {
        for (int i = 0; i < sampler::kNumTracks; ++i)
            if (stretchAffectedBy (i))
                updateStretch (i);

        const juce::SpinLock::ScopedLockType sl (lock);
        renderLocked (outputs, numOutputs, numFrames, events, numEvents, trackOuts);
        return;
    }

    const juce::SpinLock::ScopedTryLockType sl (lock);
    if (sl.isLocked()) // else a sample is being swapped; skip one block rather than wait
        renderLocked (outputs, numOutputs, numFrames, events, numEvents, trackOuts);
}

// The caller holds lock.
void SamplerEngine::renderLocked (float* const* outputs, int numOutputs, int numFrames,
                                  const sampler::StepEvent* events, int numEvents, const TrackOuts* trackOuts)
{

    const auto triggers = pendingTriggers.exchange (0);
    const auto releases = pendingReleases.exchange (0);
    const bool stopEverything = pendingStopAll.exchange (0) != 0;
    const double rate = outputRate.load();

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto& t = tracks[(size_t) i];
        const auto* sample = t.sample.get();

        if (sample == nullptr)
        {
            t.playPosition.store (-1.0);
            continue;
        }

        // Stretch to BPM plays the stretched copy, with the markers mapped
        // onto it. Until the first copy is ready it plays the original.
        const StretchedSample* stretched = nullptr;
        if (t.stretchOn.load() && t.stretched != nullptr && t.stretched->source.get() == sample)
            stretched = t.stretched.get();

        const auto& audio = stretched != nullptr ? stretched->buffer : sample->buffer;
        const int64_t audioLength = audio.getNumSamples();
        const double mapStart = stretched != nullptr ? stretched->sourceStart : 0.0;
        const double mapScale = stretched != nullptr ? stretched->scale : 1.0;
        auto toPlayed = [&] (double frame) { return juce::jlimit (0.0, (double) audioLength, (frame - mapStart) * mapScale); };

        sampler::Region region { t.start.load(), t.end.load(), t.loopStart.load(), t.loopEnd.load(), t.loop.load() };
        if (stretched != nullptr)
            region = sampler::normaliseRegion ({ toPlayed (region.start), toPlayed (region.end),
                                                 toPlayed (region.loopStart), toPlayed (region.loopEnd), region.loop },
                                               (double) audioLength);

        // A new copy replaced the one the voice was reading: carry on from the
        // same point of the sample.
        if (&audio != t.voiceBuffer || ! juce::approximatelyEqual (mapStart, t.voiceStart)
            || ! juce::approximatelyEqual (mapScale, t.voiceScale))
        {
            if (t.voice.isActive())
                t.voice.setPosition (toPlayed (t.voiceStart + t.voice.getPosition() / t.voiceScale));
            t.voiceBuffer = &audio;
            t.voiceStart = mapStart;
            t.voiceScale = mapScale;
        }

        const unsigned bit = 1u << (unsigned) i;
        const double increment = sample->sampleRate / rate
                               * sampler::pitchRatio (t.pitchSemitones.load(), t.pitchCents.load());
        t.voice.setIncrement (increment);
        t.voice.setEnvelope ({ t.attackMs.load(), t.decayMs.load(), t.sustain.load(), t.releaseMs.load() }, rate);

        t.mix.setTarget (sampler::trackGains (t.volumeDb.load(), t.pan.load()));
        t.filter.setParameters ((sampler::FilterType) t.filterType.load(), t.filterCutoff.load(), t.filterResonance.load());
        if (! t.voice.isActive())
        {
            // Nothing playing, so jump; ramps only matter while sounding.
            t.mix.snap();
            t.filter.snap();
            t.filter.reset();
        }

        // Muted or left out by solo just now: fade out what is still ringing.
        const bool silencedNow = t.silenced.load();
        if (stopEverything || (silencedNow && ! t.wasSilenced))
            t.voice.stop();
        t.wasSilenced = silencedNow;

        if ((triggers & bit) != 0)
        {
            t.voice.trigger (region, increment, velocityGain (pendingVelocity[(size_t) i].load()));
        }
        else if ((releases & bit) != 0 && region.loop)
        {
            t.voice.release(); // envelope release, or the short fade without one
        }

        // This track's own output, or the main one.
        float* out[2] { numOutputs > 0 ? outputs[0] : nullptr, numOutputs > 1 ? outputs[1] : nullptr };
        if (trackOuts != nullptr)
            if (const auto& own = (*trackOuts)[(size_t) i]; own.left != nullptr || own.right != nullptr)
            {
                out[0] = own.left;
                out[1] = own.right;
            }

        // Render in segments, split at each event for this track.
        int cursor = 0;

        auto renderUntil = [&] (int frame)
        {
            if (frame <= cursor)
                return;

            float* segment[2] {};
            for (int ch = 0; ch < 2; ++ch)
                segment[ch] = out[ch] != nullptr ? out[ch] + cursor : nullptr;

            t.voice.render (audio.getArrayOfReadPointers(), audio.getNumChannels(),
                            audioLength, segment, 2, frame - cursor, region,
                            &t.mix, &t.filter);
            cursor = frame;
        };

        for (int e = 0; e < numEvents; ++e)
        {
            if (events[e].track != i)
                continue;

            renderUntil (events[e].offset);
            if (! events[e].noteOff)
                t.voice.trigger (region, increment, velocityGain (events[e].velocity));
            else if (region.loop)
                t.voice.release();
        }

        renderUntil (numFrames);

        if (! t.voice.isActive())
        {
            t.mix.snap();
            t.filter.snap();
            t.filter.reset();
        }

        t.playPosition.store (t.voice.isActive() ? mapStart + t.voice.getPosition() / mapScale : -1.0);
    }
}
