#pragma once

#include "Envelope.h"
#include "MidiMap.h"
#include "Mixer.h"
#include "Timing.h"
#include "TimeStretch.h"
#include "TrackFx.h"
#include "Voice.h"

#include <juce_core/juce_core.h>

#include <array>
#include <memory>

// Everything a project saves. Plain data, so saving and loading can be tested
// without any UI.
struct TrackState
{
    juce::File sample;                 // absolute path; invalid File = empty track
    sampler::Region region;            // in source frames; region.loop = loop mode
    sampler::NoteValue noteValue = sampler::NoteValue::sixteenth;
    int numSteps = 16;
    uint32_t stepMask = 0;
    bool muted = false;
    float volumeDb = sampler::kDefaultVolumeDb; // missing in older projects: 0 dB
    float pan = 0.0f;                           // missing in older projects: centre
    // Missing in older projects: no pitch change, filter off.
    float pitchSemitones = 0.0f;
    float pitchCents = 0.0f;
    sampler::FilterType filterType = sampler::FilterType::off;
    float filterCutoff = sampler::kDefaultCutoffHz;
    float filterResonance = sampler::kDefaultResonance;
    // Stretch to BPM; missing in older projects: off.
    bool stretchOn = false;
    double stretchBeats = 4.0;
    juce::String name;                          // empty = default "Track N"
    bool soloed = false;                        // missing in older projects: off
    sampler::EnvelopeSettings envelope;         // missing in older projects: no attack, full sustain
    // The bytes of the sample file, when they are kept in memory (the plugin).
    // Saving writes these, so `sample` need not exist.
    std::shared_ptr<const juce::MemoryBlock> sampleData;
};

struct ProjectState
{
    double bpm = 120.0;
    std::array<TrackState, sampler::kNumTracks> tracks;
};

// A project is a folder named "<name>.sampler" holding project.json and a
// samples/ folder with a copy of every sample it uses, so it can be moved or
// backed up as one unit.
namespace project
{
constexpr const char* extension = ".sampler";
constexpr int formatVersion = 1;

// Saves state into folder (created if needed). Samples outside the folder are
// copied into folder/samples. Returns an error message, or empty on success.
juce::String save (const ProjectState& state, const juce::File& folder);

// Loads folder/project.json. Sample paths come back absolute. Returns an
// error message, or empty on success.
juce::String load (const juce::File& folder, ProjectState& state);

// project.json as a var. sampleNames holds what to write as each track's
// sample (empty = no sample).
using SampleNames = std::array<juce::String, sampler::kNumTracks>;
juce::var toVar (const ProjectState& state, const SampleNames& sampleNames);

// The reverse. Fills in everything but TrackState::sample; the names come back
// in sampleNames. Returns an error message, or empty on success.
juce::String fromVar (const juce::var& root, ProjectState& state, SampleNames& sampleNames);

// Makes sure a chosen path ends in ".sampler".
juce::File withExtension (const juce::File& chosen);

// Track names: one line, trimmed, at most maxTrackNameLength characters.
// An empty name shows as the default "Track N".
constexpr int maxTrackNameLength = 32;
juce::String cleanTrackName (const juce::String& name);
juce::String displayTrackName (int track, const juce::String& name);

// The name to store for a track: cleaned, or empty when it is just the default.
juce::String customTrackName (int track, const juce::String& name);
} // namespace project
