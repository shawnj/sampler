#include "PatternExporter.h"

#include "Sequencer.h"

namespace exporter
{
namespace
{
constexpr int blockSize = 512;
constexpr int maxEvents = 256;

std::unique_ptr<juce::AudioFormat> makeFormat (Format format)
{
    if (format == Format::aiff)
        return std::make_unique<juce::AiffAudioFormat>();
    return std::make_unique<juce::WavAudioFormat>();
}

bool anySounding (const SamplerEngine& engine)
{
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (engine.getPlayPosition (i) >= 0.0)
            return true;
    return false;
}
} // namespace

bool Track::sounds() const noexcept
{
    const auto steps = (unsigned) sampler::clampSteps (numSteps);
    const uint32_t laneBits = steps >= 32 ? 0xffffffffu : ((1u << steps) - 1u);
    return sample != nullptr && ! muted && (stepMask & laneBits) != 0;
}

bool Pattern::anySoloed() const noexcept
{
    for (const auto& t : tracks)
        if (t.soloed)
            return true;
    return false;
}

bool Pattern::audible (int track) const noexcept
{
    const auto& t = tracks[(size_t) track];
    return sampler::isTrackAudible (t.muted, t.soloed, anySoloed());
}

bool Pattern::sounds (int track) const noexcept
{
    return tracks[(size_t) track].sounds() && audible (track);
}

sampler::CycleLength Pattern::cycle() const noexcept
{
    std::array<sampler::LaneLength, sampler::kNumTracks> lanes;
    for (size_t i = 0; i < lanes.size(); ++i)
        lanes[i] = { tracks[i].numSteps, tracks[i].noteValue, sounds ((int) i) };
    return sampler::patternCycle (lanes);
}

const char* extension (Format format) noexcept
{
    return format == Format::aiff ? ".aif" : ".wav";
}

juce::Array<int> bitDepthsFor (Format)
{
    return { 16, 24, 32 };
}

int64_t lengthInSixteenths (const Pattern& pattern, const Options& options) noexcept
{
    return options.bars > 0 ? sampler::clampExportBars (options.bars) * sampler::kSixteenthsPerBar
                            : pattern.cycle().sixteenths;
}

int64_t lengthInFrames (const Pattern& pattern, const Options& options) noexcept
{
    return sampler::sixteenthsToFrames (lengthInSixteenths (pattern, options), pattern.bpm, options.sampleRate);
}

bool Result::clipped (const Options& options) const noexcept
{
    const bool isFloat = options.format == Format::wav && options.bitDepth == 32;
    return ! isFloat && peak > 1.0f;
}

bool render (const Pattern& pattern, double sampleRate, int64_t lengthFrames, bool ringOut,
             int onlyTrack, const Sink& sink, const Progress& progress)
{
    if (sampleRate <= 0.0 || lengthFrames <= 0)
        return false;

    SamplerEngine engine (false); // stretches below, on this thread
    sampler::Sequencer sequencer;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        const auto& t = pattern.tracks[(size_t) i];
        if (t.sample != nullptr)
        {
            engine.setSample (i, t.sample);
            engine.setRegion (i, t.region);
            engine.setLooping (i, t.region.loop);
        }
        engine.setVolumeDb (i, t.volumeDb);
        engine.setPan (i, t.pan);
        engine.setPitch (i, t.pitchSemitones, t.pitchCents);
        engine.setFilter (i, t.filterType, t.filterCutoff, t.filterResonance);
        engine.setEnvelope (i, t.envelope);
        if (t.sample != nullptr)
            engine.setStretch (i, t.stretchOn, t.stretchBeats);

        sequencer.setPattern (i, t.stepMask, t.numSteps, t.noteValue);
        sequencer.setMuted (i, ! pattern.audible (i) || (onlyTrack >= 0 && onlyTrack != i));
    }

    sequencer.setBpm (pattern.bpm);
    engine.setTempo (pattern.bpm);
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (pattern.tracks[(size_t) i].stretchOn && (onlyTrack < 0 || onlyTrack == i))
            engine.updateStretch (i);
    engine.prepare (sampleRate);
    sequencer.setPlaying (true);

    juce::AudioBuffer<float> block (2, blockSize);
    std::array<sampler::StepEvent, maxEvents> events;

    const auto maxRing = ringOut ? (int64_t) (kMaxRingOutSeconds * sampleRate) : 0;
    const auto totalForProgress = (double) (lengthFrames + maxRing);
    int64_t done = 0;
    int blocksSinceReport = 0;

    auto renderBlock = [&] (int n, bool withSteps)
    {
        block.clear();
        const int numEvents = withSteps ? sequencer.advance (sampleRate, n, events.data(), maxEvents) : 0;
        engine.render (block.getArrayOfWritePointers(), 2, n, events.data(), numEvents);
        if (! sink (block.getArrayOfReadPointers(), n))
            return false;

        done += n;
        if (progress && ++blocksSinceReport >= 64)
        {
            blocksSinceReport = 0;
            if (! progress ((double) done / totalForProgress))
                return false;
        }
        return true;
    };

    while (done < lengthFrames)
        if (! renderBlock ((int) std::min<int64_t> (blockSize, lengthFrames - done), true))
            return false;

    if (ringOut)
    {
        // No new steps; loops get a note-off (their envelope release, or the
        // usual short fade) and one-shots play to their end, up to the
        // ring-out limit.
        sequencer.setPlaying (false);
        for (int i = 0; i < sampler::kNumTracks; ++i)
            engine.release (i);

        const auto end = lengthFrames + maxRing;
        while (done < end && anySounding (engine))
            if (! renderBlock ((int) std::min<int64_t> (blockSize, end - done), false))
                return false;
    }

    return ! progress || progress (1.0);
}

juce::AudioBuffer<float> renderToBuffer (const Pattern& pattern, double sampleRate, int64_t lengthFrames,
                                         bool ringOut, int onlyTrack)
{
    const auto capacity = lengthFrames + (ringOut ? (int64_t) (kMaxRingOutSeconds * sampleRate) : 0);
    juce::AudioBuffer<float> out (2, (int) juce::jmax<int64_t> (0, capacity));
    out.clear();
    int written = 0;

    render (pattern, sampleRate, lengthFrames, ringOut, onlyTrack,
            [&] (const float* const* channels, int n)
            {
                for (int ch = 0; ch < 2; ++ch)
                    out.copyFrom (ch, written, channels[ch], n);
                written += n;
                return true;
            });

    out.setSize (2, written, true);
    return out;
}

juce::File mixFileFor (const juce::File& chosen, Format format)
{
    if (format == Format::aiff && chosen.hasFileExtension ("aiff"))
        return chosen;
    return chosen.withFileExtension (extension (format));
}

juce::File stemFile (const juce::File& mixFile, int track, const juce::String& trackName)
{
    const auto name = mixFile.getFileNameWithoutExtension() + " - " + juce::String (track + 1) + " " + trackName;
    return mixFile.getSiblingFile (juce::File::createLegalFileName (name.trim()) + mixFile.getFileExtension());
}

juce::String exportPattern (const Pattern& pattern, const Options& options, const juce::File& chosenFile,
                            Result& result, const Progress& progress)
{
    result = {};
    const auto mixFile = mixFileFor (chosenFile, options.format);
    const auto length = lengthInFrames (pattern, options);
    const auto format = makeFormat (options.format);

    if (! bitDepthsFor (options.format).contains (options.bitDepth))
        return juce::String (options.bitDepth) + "-bit is not available for this format.";

    // The mix first, then a stem for each track that makes sound.
    struct Job { int track; juce::File file; };
    std::vector<Job> jobs { { -1, mixFile } };
    if (options.stems)
        for (int i = 0; i < sampler::kNumTracks; ++i)
            if (pattern.sounds (i))
                jobs.push_back ({ i, stemFile (mixFile, i, pattern.tracks[(size_t) i].name) });

    if (const auto made = mixFile.getParentDirectory().createDirectory(); made.failed())
        return "Could not create " + mixFile.getParentDirectory().getFullPathName() + ": " + made.getErrorMessage();

    using WriterOptions = juce::AudioFormatWriterOptions;
    const auto writerOptions = WriterOptions()
                                   .withSampleRate (options.sampleRate)
                                   .withNumChannels (2)
                                   .withBitsPerSample (options.bitDepth)
                                   .withSampleFormat (options.bitDepth == 32 && options.format == Format::wav
                                                          ? WriterOptions::SampleFormat::floatingPoint
                                                          : WriterOptions::SampleFormat::integral);

    auto abandon = [&]
    {
        for (const auto& f : result.files)
            f.deleteFile();
        result.files.clear();
    };

    for (size_t j = 0; j < jobs.size(); ++j)
    {
        const auto& job = jobs[j];

        // FileOutputStream appends to an existing file, so start from nothing.
        if (job.file.exists() && ! job.file.deleteFile())
        {
            abandon();
            return "Could not replace " + job.file.getFullPathName() + ".";
        }

        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (job.file);
        if (auto* fos = dynamic_cast<juce::FileOutputStream*> (stream.get()); fos == nullptr || fos->failedToOpen())
        {
            abandon();
            return "Could not write to " + job.file.getFullPathName() + ".";
        }

        auto writer = format->createWriterFor (stream, writerOptions);
        if (writer == nullptr)
        {
            abandon();
            return "This bit depth or sample rate cannot be written to " + format->getFormatName() + ".";
        }
        result.files.add (job.file);

        float peak = 0.0f;
        bool cancelled = false;
        const bool ok = render (pattern, options.sampleRate, length, options.ringOut, job.track,
                                [&] (const float* const* channels, int n)
                                {
                                    if (job.track < 0)
                                        for (int ch = 0; ch < 2; ++ch)
                                            peak = juce::jmax (peak, juce::FloatVectorOperations::findMaximum (channels[ch], n),
                                                               -juce::FloatVectorOperations::findMinimum (channels[ch], n));
                                    return writer->writeFromFloatArrays (channels, 2, n);
                                },
                                [&] (double p)
                                {
                                    cancelled = progress && ! progress (((double) j + p) / (double) jobs.size());
                                    return ! cancelled;
                                });

        writer.reset(); // writes the header and closes the file

        if (cancelled)
        {
            abandon();
            result.cancelled = true;
            return {};
        }

        if (! ok)
        {
            abandon();
            return "Could not write " + job.file.getFileName() + ". The disk may be full.";
        }

        if (job.track < 0)
            result.peak = peak;
    }

    return {};
}
} // namespace exporter
