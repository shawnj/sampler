#pragma once

#include "AppSettings.h"
#include "TrackParameter.h"
#include "session/SamplerSession.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <vector>

// The sampler as a plugin instrument. The host supplies the transport, tempo
// and MIDI, and stores the whole session, samples included, in its project.
class SamplerProcessor final : public juce::AudioProcessor
{
public:
    SamplerProcessor();

    SamplerSession session { SamplerSession::Options { true, true } };
    AppSettings settings { "Sampler Plugin" }; // export choices, shared by all instances

    // Sends a track to its own output instead of the main mix. If the host
    // does not use that output, the track stays in the mix.
    bool hasOwnOutput (int track) const { return ownOutput[(size_t) track].load(); }
    void setOwnOutput (int track, bool own) { ownOutput[(size_t) track] = own; }

    // Tells the host what was edited in the window, so it can record the
    // automation and knows that its project has changed. The window calls this
    // from its timer, and once more when it closes.
    void tellHostAboutEdits (bool closing = false);

    // Size of the window, kept with the project.
    std::atomic<int> editorWidth { 0 };

    void prepareToPlay (double sampleRate, int maximumBlockSize) override;
    void releaseResources() override {}
    void reset() override { session.engine.stopAll(); }
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Sampler"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    // The lanes play without any input, so the host must never put the plugin
    // to sleep because nothing is coming in.
    double getTailLengthSeconds() const override { return std::numeric_limits<double>::infinity(); }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destination) override;
    void setStateInformation (const void* data, int size) override;

private:
    using Events = std::array<sampler::StepEvent, 512>;

    static BusesProperties makeBuses();
    void addParameters();
    sampler::HostPosition readHostPosition();
    int addMidi (const juce::MidiBuffer& midi, Events& events, int count, int numFrames);
    juce::var stateToVar (const ProjectState& state) const;
    juce::String describeUnautomatedState() const;

    std::vector<TrackParameter*> trackParameters; // owned by the AudioProcessor
    std::array<std::atomic<bool>, sampler::kNumTracks> ownOutput {};
    std::atomic<bool> restoring { false }; // a state is being restored
    std::atomic<bool> restored { false };  // one was, since the last check for edits

    // Audio thread only.
    bool wasPlaying = false;

    // Message thread only.
    juce::String knownState;
    int ticksSinceStateCheck = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplerProcessor)
};
