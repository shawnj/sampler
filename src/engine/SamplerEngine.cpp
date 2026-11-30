#include "SamplerEngine.h"

SamplerEngine::SamplerEngine()
{
    formatManager.registerBasicFormats(); // WAV, AIFF (and FLAC/Ogg where built)

    for (auto& v : pendingVelocity)
        v.store (1.0f);
}

juce::String SamplerEngine::loadFile (int track, const juce::File& file)
{
    jassert (juce::MessageManager::existsAndIsCurrentThread());

    const auto ext = file.getFileExtension().toLowerCase();
    if (ext != ".wav" && ext != ".aif" && ext != ".aiff")
        return "Only WAV and AIFF files can be loaded.";

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));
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
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        auto& t = tracks[(size_t) track];
        old = std::move (t.sample);
        t.sample = std::move (sample);
        t.voice.kill();
        t.start = 0.0;
        t.end = length;
        t.loopStart = 0.0;
        t.loopEnd = length;
        t.playPosition = -1.0;
    }
    // `old` is released here, never on the audio thread.
}

void SamplerEngine::clearTrack (int track)
{
    std::shared_ptr<const SampleData> old;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        auto& t = tracks[(size_t) track];
        old = std::move (t.sample);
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
}

void SamplerEngine::setLooping (int track, bool shouldLoop)
{
    tracks[(size_t) track].loop = shouldLoop;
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

void SamplerEngine::render (float* const* outputs, int numOutputs, int numFrames,
                            const sampler::StepEvent* events, int numEvents)
{
    const juce::SpinLock::ScopedTryLockType sl (lock);
    if (! sl.isLocked())
        return; // a sample is being swapped; skip one block rather than wait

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

        const sampler::Region region { t.start.load(), t.end.load(), t.loopStart.load(), t.loopEnd.load(), t.loop.load() };
        const unsigned bit = 1u << (unsigned) i;
        const double increment = sample->sampleRate / rate
                               * sampler::pitchRatio (t.pitchSemitones.load(), t.pitchCents.load());
        t.voice.setIncrement (increment);

        t.mix.setTarget (sampler::trackGains (t.volumeDb.load(), t.pan.load()));
        t.filter.setParameters ((sampler::FilterType) t.filterType.load(), t.filterCutoff.load(), t.filterResonance.load());
        if (! t.voice.isActive())
        {
            // Nothing playing, so jump; ramps only matter while sounding.
            t.mix.snap();
            t.filter.snap();
            t.filter.reset();
        }

        if (stopEverything)
            t.voice.stop();

        if ((triggers & bit) != 0)
        {
            // Velocity curve: gentle square law, so soft hits are still audible.
            const float v = pendingVelocity[(size_t) i].load();
            t.voice.trigger (region, increment, v * v * 0.5f + v * 0.5f);
        }
        else if ((releases & bit) != 0 && region.loop)
        {
            t.voice.stop();
        }

        // Render in segments, retriggering at each sequencer step for this track.
        int cursor = 0;

        auto renderUntil = [&] (int frame)
        {
            if (frame <= cursor)
                return;

            float* segment[2] {};
            for (int ch = 0; ch < juce::jmin (2, numOutputs); ++ch)
                segment[ch] = outputs[ch] != nullptr ? outputs[ch] + cursor : nullptr;

            t.voice.render (sample->buffer.getArrayOfReadPointers(), sample->buffer.getNumChannels(),
                            sample->getLength(), segment, juce::jmin (2, numOutputs), frame - cursor, region,
                            &t.mix, &t.filter);
            cursor = frame;
        };

        for (int e = 0; e < numEvents; ++e)
        {
            if (events[e].track != i)
                continue;

            renderUntil (events[e].offset);
            t.voice.trigger (region, increment, 1.0f);
        }

        renderUntil (numFrames);

        if (! t.voice.isActive())
        {
            t.mix.snap();
            t.filter.snap();
            t.filter.reset();
        }

        t.playPosition.store (t.voice.isActive() ? t.voice.getPosition() : -1.0);
    }
}
