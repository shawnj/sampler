// Records a known signal through Recorder at each bit depth and reads the
// WAV back to check format, length and content.

#include "engine/Recorder.h"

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

static void recordAndVerify (int bitDepth, int channels, double rate)
{
    const auto file = juce::File::createTempFile (".wav");
    Recorder recorder;
    CHECK (recorder.start (file, rate, channels, bitDepth).isEmpty());
    CHECK (recorder.isRecording());

    // Half a second of a 440 Hz sine (left) and its inverse (right), in
    // 256-frame blocks like an audio callback.
    constexpr int block = 256;
    const int total = (int) (rate / 2);
    juce::AudioBuffer<float> buf (2, block);
    int written = 0;

    while (written < total)
    {
        const int n = juce::jmin (block, total - written);
        for (int i = 0; i < n; ++i)
        {
            const auto v = 0.5f * std::sin (juce::MathConstants<float>::twoPi * 440.0f * (float) (written + i) / (float) rate);
            buf.setSample (0, i, v);
            buf.setSample (1, i, -v);
        }
        recorder.process (buf.getArrayOfReadPointers(), channels, n);
        written += n;

        // Give the background writer time, as a real-time callback would.
        juce::Thread::sleep (1);
    }

    CHECK (juce::approximatelyEqual (recorder.getSecondsRecorded(), 0.5));
    CHECK (recorder.stop() == file);
    CHECK (! recorder.isRecording());

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    CHECK (reader != nullptr);

    if (reader != nullptr)
    {
        CHECK ((int) reader->bitsPerSample == bitDepth);
        CHECK (reader->usesFloatingPointData == (bitDepth == 32));
        CHECK ((int) reader->numChannels == channels);
        CHECK (juce::approximatelyEqual (reader->sampleRate, rate));
        CHECK (reader->lengthInSamples == total);

        juce::AudioBuffer<float> back (channels, total);
        reader->read (&back, 0, total, 0, true, channels > 1);

        // 16-bit quantisation error is about 3e-5.
        const float tolerance = bitDepth == 16 ? 1.0e-4f : 1.0e-6f;
        float maxError = 0.0f;
        for (int i = 0; i < total; ++i)
        {
            const auto v = 0.5f * std::sin (juce::MathConstants<float>::twoPi * 440.0f * (float) i / (float) rate);
            maxError = juce::jmax (maxError, std::abs (back.getSample (0, i) - v));
            if (channels > 1)
                maxError = juce::jmax (maxError, std::abs (back.getSample (1, i) + v));
        }
        CHECK (maxError < tolerance);
        std::printf ("%2d-bit %s %.0f Hz: %lld frames, max error %.2g\n", bitDepth, channels > 1 ? "stereo" : "mono  ",
                     rate, (long long) reader->lengthInSamples, (double) maxError);
    }

    reader.reset();
    file.deleteFile();
}

static void testErrors()
{
    Recorder recorder;
    CHECK (recorder.start (juce::File::createTempFile (".wav"), 48000.0, 0, 24).isNotEmpty()); // no inputs
    CHECK (! recorder.isRecording());
    CHECK (recorder.stop() == juce::File());
}

static void testRecordingsFolder()
{
    const auto fallback = Recorder::getDefaultRecordingsFolder();
    CHECK (fallback.getFileName() == "Recordings");
    CHECK (fallback.getParentDirectory().getFileName() == "Sampler");

    // Nothing chosen, or a saved path that can't be used: the default.
    CHECK (Recorder::resolveRecordingsFolder ({}) == fallback);
    CHECK (Recorder::resolveRecordingsFolder ("relative/folder") == fallback);

    const auto chosen = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getNonexistentChildFile ("sampler-recordings-test", {});
    CHECK (Recorder::resolveRecordingsFolder (chosen.getFullPathName()) == fallback); // not created yet

    // A chosen folder that exists is used.
    CHECK (chosen.createDirectory().wasOk());
    CHECK (Recorder::resolveRecordingsFolder (chosen.getFullPathName()) == chosen);

    // A file is not a folder.
    const auto file = chosen.getChildFile ("not-a-folder.txt");
    CHECK (file.replaceWithText ("x"));
    CHECK (Recorder::resolveRecordingsFolder (file.getFullPathName()) == fallback);

    // New recordings are named after the track and land in the chosen folder.
    const auto take = Recorder::makeRecordingFile (chosen, 2);
    CHECK (take.getParentDirectory() == chosen);
    CHECK (take.getFileName().startsWith ("Track 3 "));
    CHECK (take.hasFileExtension ("wav"));
    CHECK (! take.exists());

    // Recording into the chosen folder writes the file there.
    {
        Recorder recorder;
        CHECK (recorder.start (take, 48000.0, 1, 24).isEmpty());
        juce::AudioBuffer<float> buf (1, 256);
        buf.clear();
        recorder.process (buf.getArrayOfReadPointers(), 1, 256);
        CHECK (recorder.stop() == take);
        CHECK (take.existsAsFile());
    }

    // Removing the folder (e.g. unplugging the drive) falls back again.
    CHECK (chosen.deleteRecursively());
    CHECK (Recorder::resolveRecordingsFolder (chosen.getFullPathName()) == fallback);
    std::printf ("Recordings folder: chosen, missing and default cases ok\n");
}

int main()
{

    for (int bits : { 16, 24, 32 })
    {
        recordAndVerify (bits, 1, 44100.0);
        recordAndVerify (bits, 2, 48000.0);
    }
    recordAndVerify (24, 2, 96000.0);
    testErrors();
    testRecordingsFolder();

    if (failures == 0)
        std::printf ("All recorder tests passed\n");

    return failures == 0 ? 0 : 1;
}
