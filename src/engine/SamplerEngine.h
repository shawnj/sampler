#pragma once

#include "Envelope.h"
#include "MidiMap.h"
#include "Mixer.h"
#include "Sequencer.h"
#include "TimeStretch.h"
#include "TrackFx.h"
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
    std::shared_ptr<const juce::MemoryBlock> fileData; // the whole file, if loaded with loadFileData

    int64_t getLength() const noexcept { return buffer.getNumSamples(); }
    double getLengthSeconds() const noexcept { return (double) getLength() / sampleRate; }
};

// A time-stretched copy of part of a sample (Stretch to BPM). Source frame x
// plays at frame (x - sourceStart) * scale of buffer. Immutable once made.
struct StretchedSample
{
    std::shared_ptr<const SampleData> source;
    juce::AudioBuffer<float> buffer;
    double sourceStart = 0.0; // first source frame stretched
    double sourceCount = 0.0; // source frames stretched
    double factor = 1.0;      // requested output / input length
    double scale = 1.0;       // actual output / input length

    double toPlayed (double sourceFrame) const noexcept { return (sourceFrame - sourceStart) * scale; }
    double toSource (double playedFrame) const noexcept { return sourceStart + playedFrame / scale; }
};

// The six sample tracks and their voices.
//
// Threads: the message thread loads samples and edits markers; the MIDI
// thread queues triggers; the audio thread renders. Samples are swapped under
// a SpinLock that the audio thread only try-locks, and old samples are always
// released on the message thread, so the audio thread never blocks or frees.
class SamplerEngine
{
public:
    // With backgroundStretching, Stretch to BPM re-renders on a worker thread
    // whenever a setting it depends on changes (the app). Without it nothing
    // is stretched until updateStretch() is called (offline export).
    explicit SamplerEngine (bool backgroundStretching = true);
    ~SamplerEngine();

    // --- Message thread -----------------------------------------------------

    // Loads a WAV or AIFF file into a track. Returns an error message, or an
    // empty string on success. Markers reset to the whole file. Any thread
    // but the audio thread may call it, one call at a time.
    juce::String loadFile (int track, const juce::File& file);

    // Same, from the bytes of a file, which the sample keeps so that they can
    // be saved again. file gives the name and need not exist.
    juce::String loadFileData (int track, std::shared_ptr<const juce::MemoryBlock> data, const juce::File& file);

    // Puts an already loaded sample into a track (shared, not copied), with
    // markers reset to the whole sample. Used by the offline exporter, which
    // renders with its own engine on a worker thread; any thread that is not
    // the audio thread may call it.
    void setSample (int track, std::shared_ptr<const SampleData> sample);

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

    // Pitch in semitones (-24..+24) plus fine tune in cents (-100..+100),
    // by resampling. Applies to a playing voice straight away.
    float getPitchSemitones (int track) const { return tracks[(size_t) track].pitchSemitones.load(); }
    float getPitchCents (int track) const { return tracks[(size_t) track].pitchCents.load(); }
    void setPitch (int track, float semitones, float cents);

    // Filter type, cutoff (20 Hz..20 kHz) and resonance (0..1). Cutoff and
    // resonance glide over ~20 ms and type changes crossfade, so moves never click.
    sampler::FilterType getFilterType (int track) const { return (sampler::FilterType) tracks[(size_t) track].filterType.load(); }
    float getFilterCutoff (int track) const { return tracks[(size_t) track].filterCutoff.load(); }
    float getFilterResonance (int track) const { return tracks[(size_t) track].filterResonance.load(); }
    void setFilter (int track, sampler::FilterType type, float cutoffHz, float resonance);

    // Amplitude envelope (attack, decay, sustain, release). Applies to the
    // next block, including to a sound already playing. Release runs on
    // note-off in Loop mode; in one-shot mode it fades out the end of the
    // sample instead (see sampler::Voice::render).
    sampler::EnvelopeSettings getEnvelope (int track) const;
    void setEnvelope (int track, sampler::EnvelopeSettings envelope);

    // Stretch to BPM: when on, the track's span (the loop in loop mode, else
    // Start to End) is time-stretched, pitch kept, to last `beats` at the
    // tempo. Loading a sample turns it off.
    bool isStretchOn (int track) const { return tracks[(size_t) track].stretchOn.load(); }
    double getStretchBeats (int track) const { return tracks[(size_t) track].stretchBeats.load(); }
    void setStretch (int track, bool on, double beats);

    // Project tempo, for Stretch to BPM.
    double getTempo() const { return tempo.load(); }
    void setTempo (double bpm);

    // Renders the track's stretched copy now, on the calling thread (not the
    // audio thread), if its settings changed since the last one.
    void updateStretch (int track);

    // True when the track is set to stretch and the audio it plays matches its
    // current settings (false while a new stretch is being rendered).
    bool isStretchReady (int track) const;

    // Current play position in source frames, or -1 when silent.
    double getPlayPosition (int track) const { return tracks[(size_t) track].playPosition.load(); }

    juce::AudioFormatManager& getFormatManager() { return formatManager; }

    // --- Any thread ---------------------------------------------------------

    void trigger (int track, float velocity);
    void release (int track); // stops a looping track (MIDI note-off)
    void stopAll();

    // Mute and solo: when a track becomes silenced, any sound it is still
    // playing fades out at once (in a few milliseconds) instead of ringing on.
    // The sequencer stops triggering it separately (Sequencer::setMuted).
    // Hits played after that (e.g. from MIDI) still sound.
    void setSilenced (int track, bool silenced);

    // --- Audio thread -------------------------------------------------------

    void prepare (double outputSampleRate);

    // A stereo pair of channels to add audio to. A null channel is skipped.
    struct StereoOut
    {
        float* left = nullptr;
        float* right = nullptr;
    };
    using TrackOuts = std::array<StereoOut, sampler::kNumTracks>;

    // Renders all tracks. events (sorted by offset) trigger or release tracks
    // at exact frames inside the block. With trackOuts, a track that has
    // channels there plays into them instead of outputs.
    void render (float* const* outputs, int numOutputs, int numFrames,
                 const sampler::StepEvent* events = nullptr, int numEvents = 0,
                 const TrackOuts* trackOuts = nullptr);

    // On while a host renders faster than real time (an offline bounce).
    // render() then waits for samples and for Stretch to BPM, instead of
    // skipping a block or playing an outdated stretch. Set it between blocks.
    void setOfflineRendering (bool offline) noexcept { offlineRendering = offline; }

    static constexpr int64_t maxFileFrames = 48000 * 60 * 10; // 10 minutes at 48 kHz

private:
    class StretchWorker;

    juce::String loadFrom (int track, std::unique_ptr<juce::AudioFormatReader> reader, const juce::File& file,
                           std::shared_ptr<const juce::MemoryBlock> data);
    void requestStretch (int track);
    void renderLocked (float* const* outputs, int numOutputs, int numFrames,
                       const sampler::StepEvent* events, int numEvents, const TrackOuts* trackOuts);
    bool stretchAffectedBy (int track) const { return tracks[(size_t) track].stretchOn.load(); }

    struct Track
    {
        std::shared_ptr<const SampleData> sample; // guarded by lock
        std::atomic<double> start { 0.0 }, end { 0.0 }, loopStart { 0.0 }, loopEnd { 0.0 };
        std::atomic<bool> loop { false };
        std::atomic<double> playPosition { -1.0 };
        std::atomic<float> volumeDb { sampler::kDefaultVolumeDb }, pan { 0.0f };
        std::atomic<float> pitchSemitones { 0.0f }, pitchCents { 0.0f };
        std::atomic<int> filterType { (int) sampler::FilterType::off };
        std::atomic<float> filterCutoff { sampler::kDefaultCutoffHz }, filterResonance { sampler::kDefaultResonance };
        std::atomic<float> attackMs { sampler::kDefaultAttackMs }, decayMs { sampler::kDefaultDecayMs },
            sustain { sampler::kDefaultSustain }, releaseMs { sampler::kDefaultReleaseMs };
        std::atomic<bool> stretchOn { false };
        std::atomic<double> stretchBeats { 4.0 };
        std::atomic<bool> silenced { false };
        bool wasSilenced = false;      // audio thread only
        std::shared_ptr<const StretchedSample> stretched; // guarded by lock
        sampler::Voice voice;          // audio thread only
        // The audio the voice is reading and how it maps to source frames, so
        // a new stretch landing mid-note carries on from the same spot.
        const void* voiceBuffer = nullptr;     // audio thread only
        double voiceStart = 0.0, voiceScale = 1.0; // audio thread only
        sampler::GainRamp mix;         // audio thread only
        sampler::TrackFilter filter;   // audio thread only
    };

    juce::AudioFormatManager formatManager;
    juce::SpinLock lock;
    std::array<Track, sampler::kNumTracks> tracks;

    std::atomic<uint32_t> pendingTriggers { 0 }, pendingReleases { 0 }, pendingStopAll { 0 };
    std::array<std::atomic<float>, sampler::kNumTracks> pendingVelocity {};
    std::atomic<double> outputRate { 44100.0 };
    std::atomic<double> tempo { 120.0 };
    bool offlineRendering = false; // audio thread only
    juce::CriticalSection stretchLock; // one stretch at a time, so an older one never lands last

    std::unique_ptr<StretchWorker> worker; // last, so it stops before the tracks go

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplerEngine)
};
