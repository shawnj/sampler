#pragma once

#include "MidiMap.h"
#include "PatternBars.h"
#include "Sequencer.h"
#include "engine/PatternExporter.h"
#include "engine/SamplerEngine.h"
#include "project/Project.h"

#include <array>
#include <atomic>

// Everything one sampler instance is playing: the engine, the step sequencer,
// and the state neither of them keeps (lane patterns, mix, mute, solo, names
// and tempo as they were set).
//
// It has no UI, so a session can play, save and load without a window. The
// window shows a session and edits it through these setters, which pass each
// change on to the engine and the sequencer.
//
// Threads: any thread but the audio thread may call anything here; a host may
// save or restore a plugin from any of its threads. The audio thread uses
// engine, sequencer, and the functions marked real-time safe.
class SamplerSession
{
public:
    struct Lane
    {
        sampler::NoteValue noteValue = sampler::NoteValue::sixteenth;
        int numSteps = 16;
        uint32_t stepMask = 0;
        bool muted = false;
        bool soloed = false;
        float volumeDb = sampler::kDefaultVolumeDb;
        float pan = 0.0f;
        juce::String name;     // empty = default "Track N"
        juce::File sampleFile; // source of the loaded sample; invalid = empty track
    };

    struct Options
    {
        bool backgroundStretching = true; // see SamplerEngine
        bool keepSampleFiles = false;     // keep each sample's file in memory, so capture() includes it
    };

    SamplerSession() : SamplerSession (Options()) {}
    explicit SamplerSession (Options options);

    SamplerEngine engine;
    sampler::Sequencer sequencer;

    Lane getLane (int track) const;

    double getBpm() const { return bpm.load(); }
    void setBpm (double newBpm); // real-time safe

    // Stopping also stops every sound that is playing.
    void setPlaying (bool shouldPlay);

    void setPattern (int track, sampler::NoteValue noteValue, int numSteps, uint32_t stepMask);
    void setTrackName (int track, const juce::String& name);

    // Real-time safe.
    bool isMuted (int track) const { return muted[(size_t) track].load(); }
    bool isSoloed (int track) const { return soloed[(size_t) track].load(); }
    void setMuted (int track, bool shouldBeMuted);
    void setSoloed (int track, bool shouldBeSoloed);
    void setMix (int track, float volumeDb, float pan);

    // Works out which lanes play from every lane's mute and solo. The setters
    // do this; a plugin also does it on every block, because its host may
    // change several of them at once from different threads. Real-time safe.
    void updateMuteSolo();

    // The name to show: the track's own, or "Track N".
    juce::String getDisplayName (int track) const;

    // True when another track's solo leaves this one silent.
    bool isSilencedBySolo (int track) const;

    // Returns an error message, or an empty string on success.
    juce::String loadSample (int track, const juce::File& file);

    // Same, from the bytes of a file, which are kept. file gives the name and
    // need not exist.
    juce::String loadSampleData (int track, std::shared_ptr<const juce::MemoryBlock> data, const juce::File& file);

    // Points a loaded track at another copy of the same sample file.
    void setSampleFile (int track, const juce::File& file);

    // Total size of the sample files kept in memory.
    int64_t getSampleFileBytes() const;

    // True if any track has a sample.
    bool hasContent() const;

    // Stops, empties every track and goes back to the defaults.
    void reset();

    ProjectState capture() const;

    // Replaces everything with state. Returns one line per sample that could
    // not be loaded; those tracks stay empty.
    juce::StringArray apply (const ProjectState& state);

    // Goes up each time reset() or apply() replaces everything, so a window can
    // tell that it has to show the session again.
    int getGeneration() const { return generation.load(); }

    // A snapshot for the exporter.
    exporter::Pattern capturePattern() const;

    // The project folder this was opened from or saved to; invalid = none.
    juce::File getProjectFolder() const;
    void setProjectFolder (const juce::File& folder);

    // --- MIDI ----------------------------------------------------------------

    sampler::MidiMap getMidiMap() const; // real-time safe
    void setMidiMap (const sampler::MidiMap& map);

    // Tracks hit by a MIDI note since the last call, one bit each, for the
    // window's lights.
    void noteHit (int track) { noteHits.fetch_or (1u << (unsigned) track); } // real-time safe
    uint32_t takeNoteHits() { return noteHits.exchange (0); }

private:
    // What only non-audio threads use, guarded by lock. Volume and pan live in
    // the engine.
    struct Stored
    {
        sampler::NoteValue noteValue = sampler::NoteValue::sixteenth;
        int numSteps = 16;
        uint32_t stepMask = 0;
        juce::String name;
        juce::File sampleFile;
    };

    void pushPattern (int track);
    bool anySoloed() const;

    const Options options;
    juce::CriticalSection lock;
    std::array<Stored, sampler::kNumTracks> lanes;
    juce::File projectFolder;

    std::array<std::atomic<bool>, sampler::kNumTracks> muted {}, soloed {};
    std::atomic<double> bpm { 120.0 };
    std::atomic<int> generation { 0 };
    std::atomic<int> midiChannel { 0 };
    std::array<std::atomic<int>, sampler::kNumTracks> midiNotes {};
    std::atomic<uint32_t> noteHits { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplerSession)
};
