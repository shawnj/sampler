#pragma once

#include "PatternBars.h"
#include "Sequencer.h"
#include "engine/PatternExporter.h"
#include "engine/SamplerEngine.h"
#include "project/Project.h"

#include <array>

// Everything one sampler instance is playing: the engine, the step sequencer,
// and the state neither of them keeps (lane patterns, mix, mute, solo, names
// and tempo as they were set).
//
// It has no UI, so a session can play, save and load without a window. The
// window shows a session and edits it through these setters, which pass each
// change on to the engine and the sequencer.
//
// Use it from the message thread. The audio thread uses engine and sequencer.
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

    // See SamplerEngine for backgroundStretching.
    explicit SamplerSession (bool backgroundStretching = true);

    SamplerEngine engine;
    sampler::Sequencer sequencer;

    const Lane& getLane (int track) const { return lanes[(size_t) track]; }

    double getBpm() const { return bpm; }
    void setBpm (double newBpm);

    // Stopping also stops every sound that is playing.
    void setPlaying (bool shouldPlay);

    void setPattern (int track, sampler::NoteValue noteValue, int numSteps, uint32_t stepMask);
    void setMuted (int track, bool muted);
    void setSoloed (int track, bool soloed);
    void setMix (int track, float volumeDb, float pan);
    void setTrackName (int track, const juce::String& name);

    // The name to show: the track's own, or "Track N".
    juce::String getDisplayName (int track) const;

    // True when another track's solo leaves this one silent.
    bool isSilencedBySolo (int track) const;

    // Returns an error message, or an empty string on success.
    juce::String loadSample (int track, const juce::File& file);

    // Points a loaded track at another copy of the same sample file.
    void setSampleFile (int track, const juce::File& file) { lanes[(size_t) track].sampleFile = file; }

    // True if any track has a sample.
    bool hasContent() const;

    // Stops, empties every track and goes back to the defaults.
    void reset();

    ProjectState capture() const;

    // Replaces everything with state. Returns one line per sample that could
    // not be loaded; those tracks stay empty.
    juce::StringArray apply (const ProjectState& state);

    // A snapshot for the exporter.
    exporter::Pattern capturePattern() const;

private:
    void pushPattern (int track);
    void updateMuteSolo();
    bool anySoloed() const;

    std::array<Lane, sampler::kNumTracks> lanes;
    double bpm = 120.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplerSession)
};
