#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>

// Records the audio input to a WAV file. The audio thread pushes samples into
// a FIFO; a background thread writes them to disk, so recording never blocks
// the audio callback.
class Recorder
{
public:
    Recorder();
    ~Recorder();

    // --- Message thread -----------------------------------------------------

    // Starts writing to file. bitDepth is 16, 24 or 32 (32 = float).
    // Returns an error message, or an empty string on success.
    juce::String start (const juce::File& file, double sampleRate, int numChannels, int bitDepth);

    // Stops and finishes the file. Returns the file that was written, or an
    // invalid File if nothing was recording.
    juce::File stop();

    bool isRecording() const { return activeWriter.load() != nullptr; }
    double getSecondsRecorded() const;
    bool hasDroppedSamples() const { return dropped.load(); }

    // Where recordings go unless the user picks another folder in Settings:
    // ~/Music/Sampler/Recordings
    static juce::File getDefaultRecordingsFolder();

    // The folder to record into, given the path saved in settings. Falls back
    // to the default when the saved path is empty, not absolute, or not an
    // existing folder (for example an external drive that is unplugged).
    static juce::File resolveRecordingsFolder (const juce::String& savedPath);

    // A new, unused file name in folder, such as "Track 3 2026-11-30 14.05.09.wav".
    static juce::File makeRecordingFile (const juce::File& folder, int trackIndex);

    // --- Audio thread -------------------------------------------------------

    void process (const float* const* input, int numInputChannels, int numFrames);

private:
    juce::TimeSliceThread writerThread { "Sampler recorder" };
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> threadedWriter;

    juce::CriticalSection writerLock;
    std::atomic<juce::AudioFormatWriter::ThreadedWriter*> activeWriter { nullptr };
    std::atomic<int> channels { 0 };
    std::atomic<int64_t> framesRecorded { 0 };
    std::atomic<bool> dropped { false };
    double rate = 44100.0;
    juce::File currentFile;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Recorder)
};
