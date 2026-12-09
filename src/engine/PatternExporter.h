#pragma once

#include "MidiMap.h"
#include "PatternLength.h"
#include "SamplerEngine.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <functional>
#include <memory>

// Offline export of the drum-player pattern to WAV or AIFF.
//
// Export renders with its own SamplerEngine and Sequencer, fed from a snapshot
// of the live state, so it runs on a worker thread while the app keeps
// playing, and it sounds exactly like playback: same voices, volume, pan,
// pitch, filter, envelope, Stretch to BPM, mute and solo.
namespace exporter
{
// One track as it is when Export is pressed.
struct Track
{
    std::shared_ptr<const SampleData> sample; // null = empty track
    sampler::Region region;
    float volumeDb = sampler::kDefaultVolumeDb;
    float pan = 0.0f;
    float pitchSemitones = 0.0f;
    float pitchCents = 0.0f;
    sampler::FilterType filterType = sampler::FilterType::off;
    float filterCutoff = sampler::kDefaultCutoffHz;
    float filterResonance = sampler::kDefaultResonance;
    bool stretchOn = false;    // Stretch to BPM
    double stretchBeats = 4.0;
    sampler::EnvelopeSettings envelope;
    sampler::NoteValue noteValue = sampler::NoteValue::sixteenth;
    int numSteps = 16;
    uint32_t stepMask = 0;
    bool muted = false;
    bool soloed = false;
    juce::String name; // shown name, used for stem file names

    // True if the track makes any sound in the pattern, ignoring solo
    // (use Pattern::sounds for the answer that takes solo into account).
    bool sounds() const noexcept;
};

struct Pattern
{
    double bpm = 120.0;
    std::array<Track, sampler::kNumTracks> tracks;

    // True if any track is soloed: then only soloed tracks are heard.
    bool anySoloed() const noexcept;

    // True if the track is heard, after mute and solo.
    bool audible (int track) const noexcept;

    // True if the track makes sound in the export, after mute and solo.
    bool sounds (int track) const noexcept;

    // One full cycle of the lanes that make sound (see PatternLength.h).
    sampler::CycleLength cycle() const noexcept;
};

enum class Format
{
    wav,
    aiff
};

struct Options
{
    Format format = Format::wav;
    int bitDepth = 24;            // 16, 24 or 32 (32 is float in WAV, integer in AIFF)
    double sampleRate = 48000.0;
    int bars = 0;                 // 0 = one full pattern cycle, else 1..kMaxExportBars
    bool stems = false;           // also write one file per sounding track
    bool ringOut = false;         // let the last hits ring out past the end (not loopable)
};

constexpr double kMaxRingOutSeconds = 10.0;

const char* extension (Format format) noexcept;
juce::Array<int> bitDepthsFor (Format format);

// Length of the export in sixteenth notes, and in frames before any ring-out.
int64_t lengthInSixteenths (const Pattern& pattern, const Options& options) noexcept;
int64_t lengthInFrames (const Pattern& pattern, const Options& options) noexcept;

// Receives rendered audio, two channels, block by block.
using Sink = std::function<bool (const float* const* channels, int numFrames)>;
// Receives progress 0..1. Return false to cancel.
using Progress = std::function<bool (double)>;

// Renders the pattern from its first step. onlyTrack -1 renders the mix,
// otherwise just that track. Returns false if cancelled or the sink failed.
bool render (const Pattern& pattern, double sampleRate, int64_t lengthFrames, bool ringOut,
             int onlyTrack, const Sink& sink, const Progress& progress = {});

// Same, into a buffer (for tests and short renders).
juce::AudioBuffer<float> renderToBuffer (const Pattern& pattern, double sampleRate, int64_t lengthFrames,
                                         bool ringOut = false, int onlyTrack = -1);

// The mix file for a chosen path: the extension is set to match the format
// (.wav, or .aif unless the user typed .aiff).
juce::File mixFileFor (const juce::File& chosen, Format format);

// File name for a track's stem, next to the mix: "Beat - 2 Snare.wav".
juce::File stemFile (const juce::File& mixFile, int track, const juce::String& trackName);

struct Result
{
    juce::Array<juce::File> files; // the mix first, then any stems
    float peak = 0.0f;             // highest sample in the mix (1.0 = 0 dBFS)
    bool cancelled = false;

    // Integer formats clip above 0 dBFS.
    bool clipped (const Options& options) const noexcept;
};

// Renders and writes the mix to mixFileFor (chosenFile) plus any stems. Returns an error message, or empty on success.
// A cancelled export deletes the files it had started.
juce::String exportPattern (const Pattern& pattern, const Options& options, const juce::File& chosenFile,
                            Result& result, const Progress& progress = {});
} // namespace exporter
