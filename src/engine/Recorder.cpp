#include "Recorder.h"

Recorder::Recorder()
{
    writerThread.startThread();
}

Recorder::~Recorder()
{
    stop();
    writerThread.stopThread (2000);
}

juce::File Recorder::getDefaultRecordingsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Sampler").getChildFile ("Recordings");
}

juce::File Recorder::resolveRecordingsFolder (const juce::String& savedPath)
{
    if (savedPath.isNotEmpty() && juce::File::isAbsolutePath (savedPath) && juce::File (savedPath).isDirectory())
        return juce::File (savedPath);

    return getDefaultRecordingsFolder();
}

juce::File Recorder::makeRecordingFile (const juce::File& folder, int trackIndex)
{
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S");
    return folder
        .getChildFile ("Track " + juce::String (trackIndex + 1) + " " + stamp + ".wav")
        .getNonexistentSibling();
}

juce::String Recorder::start (const juce::File& file, double sampleRate, int numChannels, int bitDepth)
{
    stop();

    if (numChannels <= 0)
        return "No audio input is enabled. Choose an input device and channels in Settings.";

    if (sampleRate <= 0.0)
        return "The audio device is not running.";

    if (const auto result = file.getParentDirectory().createDirectory(); result.failed())
        return "Could not create " + file.getParentDirectory().getFullPathName() + ": " + result.getErrorMessage();

    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    if (auto* fos = dynamic_cast<juce::FileOutputStream*> (stream.get()); fos == nullptr || fos->failedToOpen())
        return "Could not write to " + file.getFullPathName() + ".";

    using Options = juce::AudioFormatWriterOptions;
    const auto options = Options()
                             .withSampleRate (sampleRate)
                             .withNumChannels (numChannels)
                             .withBitsPerSample (bitDepth)
                             .withSampleFormat (bitDepth == 32 ? Options::SampleFormat::floatingPoint
                                                               : Options::SampleFormat::integral);

    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (stream, options);
    if (writer == nullptr)
        return "This bit depth or sample rate cannot be written to WAV.";

    // ~1 second of buffering at the device rate.
    threadedWriter = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (writer.release(), writerThread,
                                                                               (int) sampleRate);
    rate = sampleRate;
    currentFile = file;
    framesRecorded = 0;
    dropped = false;
    channels = numChannels;

    const juce::ScopedLock sl (writerLock);
    activeWriter = threadedWriter.get();
    return {};
}

juce::File Recorder::stop()
{
    {
        const juce::ScopedLock sl (writerLock);
        activeWriter = nullptr;
    }

    if (threadedWriter == nullptr)
        return {};

    // Deleting the ThreadedWriter flushes the FIFO and closes the file.
    threadedWriter.reset();
    return std::exchange (currentFile, juce::File());
}

double Recorder::getSecondsRecorded() const
{
    return (double) framesRecorded.load() / rate;
}

void Recorder::process (const float* const* input, int numInputChannels, int numFrames)
{
    const juce::ScopedLock sl (writerLock);
    auto* writer = activeWriter.load();
    if (writer == nullptr)
        return;

    // The writer was created for a fixed channel count; skip blocks where the
    // device reports fewer (e.g. while it is being reconfigured).
    const int needed = channels.load();
    if (numInputChannels < needed)
        return;

    for (int ch = 0; ch < needed; ++ch)
        if (input[ch] == nullptr)
            return;

    if (writer->write (input, numFrames))
        framesRecorded += numFrames;
    else
        dropped = true; // disk could not keep up
}
