#pragma once

#include "MidiMap.h"
#include "Mixer.h"
#include "Sequencer.h"
#include "Voice.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <atomic>
#include <memory>

// A sample loaded into a track. Immutable once created, so the audio thread
// can read it without copying.
struct SampleData
{
    juce::AudioBuffer<float> buffer; // 1 or 2 channels
    double sampleRate = 44100.0;
    juce::File file;

    int64_t getLength() const noexcept { return buffer.getNumSamples(); }
    double getLengthSeconds() const noexcept { return (double) getLength() / sampleRate; }
};

// The four sample tracks and their voices.
//
// Threads: the message thread loads samples and edits markers; the MIDI
// thread queues triggers; the audio thread renders. Samples are swapped under
// a SpinLock that the audio thread only try-locks, and old samples are always
// released on the message thread, so the audio thread never blocks or frees.
class SamplerEngine
{
public:
    SamplerEngine();

    // --- Message thread -----------------------------------------------------

    // Loads a WAV or AIFF file into a track. Returns an error message, or an
    // empty string on success. Markers reset to the whole file.
    juce::String loadFile (int track, const juce::File& file);

    std::shared_ptr<const SampleData> getSample (int track) const;
    void clearTrack (int track);

    sampler::Region getRegion (int track) const;
    void setRegion (int track, sampler::Region region);

    bool isLooping (int track) const { return tracks[(size_t) track].loop.load(); }
    void setLooping (int track, bool shouldLoop);

    // Volume in dB (sampler::kMinVolumeDb = silent) and pan (-1 left .. +1
    // right). Changes glide over ~20 ms on the audio thread, so they never click.
    float getVolumeDb (int track) const { return tracks[(size_t) track].volumeDb.load(); }
    void setVolumeDb (int track, float db);
    float getPan (int track) const { return tracks[(size_t) track].pan.load(); }
    void setPan (int track, float pan);

    // Current play position in source frames, or -1 when silent.
    double getPlayPosition (int track) const { return tracks[(size_t) track].playPosition.load(); }

    juce::AudioFormatManager& getFormatManager() { return formatManager; }

    // --- Any thread ---------------------------------------------------------

    void trigger (int track, float velocity);
    void release (int track); // stops a looping track (MIDI note-off)
    void stopAll();

    // --- Audio thread -------------------------------------------------------

    void prepare (double outputSampleRate);
    // Renders all tracks. events (sorted by offset) trigger tracks at exact
    // frames inside the block, for the step sequencer.
    void render (float* const* outputs, int numOutputs, int numFrames,
                 const sampler::StepEvent* events = nullptr, int numEvents = 0);

    static constexpr int64_t maxFileFrames = 48000 * 60 * 10; // 10 minutes at 48 kHz

private:
    struct Track
    {
        std::shared_ptr<const SampleData> sample; // guarded by lock
        std::atomic<double> start { 0.0 }, end { 0.0 }, loopStart { 0.0 }, loopEnd { 0.0 };
        std::atomic<bool> loop { false };
        std::atomic<double> playPosition { -1.0 };
        std::atomic<float> volumeDb { sampler::kDefaultVolumeDb }, pan { 0.0f };
        sampler::Voice voice;    // audio thread only
        sampler::GainRamp mix;   // audio thread only
    };

    juce::AudioFormatManager formatManager;
    juce::SpinLock lock;
    std::array<Track, sampler::kNumTracks> tracks;

    std::atomic<uint32_t> pendingTriggers { 0 }, pendingReleases { 0 }, pendingStopAll { 0 };
    std::array<std::atomic<float>, sampler::kNumTracks> pendingVelocity {};
    std::atomic<double> outputRate { 44100.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplerEngine)
};
