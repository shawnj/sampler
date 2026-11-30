#pragma once

#include "AppSettings.h"
#include "MidiMap.h"
#include "engine/Recorder.h"
#include "engine/SamplerEngine.h"
#include "project/Project.h"
#include "ui/LaneRow.h"
#include "ui/LoopEditor.h"
#include "ui/TransportBar.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <atomic>
#include <memory>

// The main window's content: transport bar, track tabs, loop editor and the
// four drum-player lanes. It also owns the audio device and MIDI input.
//
// The audio callback advances the step sequencer, renders the sampler engine
// with the steps at exact frames, and meters the input.
class MainComponent final : public juce::Component,
                            public juce::FileDragAndDropTarget,
                            private juce::AudioIODeviceCallback,
                            private juce::MidiInputCallback,
                            private juce::ChangeListener,
                            private juce::Timer
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

    // Loads up to four files into Tracks 1-4, in order, or opens a .sampler
    // project folder (command line / Finder "Open With").
    void loadFilesIntoTracks (const juce::StringArray& files);

    bool keyPressed (const juce::KeyPress& key) override;
    void parentHierarchyChanged() override;

private:
    // Audio thread
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples, const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

    // MIDI thread
    void handleIncomingMidiMessage (juce::MidiInput* source, const juce::MidiMessage& message) override;

    // Message thread
    void changeListenerCallback (juce::ChangeBroadcaster* source) override;
    void timerCallback() override;

    void selectTrack (int index);
    void openSettings();
    void loadSample();
    void loadIntoTrack (int track, const juce::File& file);
    void trackNameChanged (int track, const juce::String& name);
    void previewTrack();
    void updateMidiMap (const sampler::MidiMap& map);
    void pushPattern (int track);
    // Projects
    void showProjectMenu (juce::Component& button);
    void newProject();
    void openProject();
    void saveProject (bool chooseLocation);
    juce::String applyProject (const juce::File& folder);
    ProjectState captureProject() const;
    void resetTracks();
    void updateWindowTitle();
    bool hasContent() const;

    void startRecording();
    void stopRecording();

    AppSettings settings;
    juce::AudioDeviceManager deviceManager;
    SamplerEngine engine;
    sampler::Sequencer sequencer;
    Recorder recorder;
    int recordingTrack = 0;

    TransportBar transport;
    std::array<juce::TextButton, sampler::kNumTracks> trackTabs;
    LoopEditor loopEditor { engine };
    std::array<std::unique_ptr<LaneRow>, sampler::kNumTracks> lanes;
    int selectedTrack = 0;

    juce::File projectFolder;                                  // invalid = unsaved project
    std::array<juce::File, sampler::kNumTracks> trackFiles;    // source file of each track's sample

    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;
    std::unique_ptr<juce::FileChooser> fileChooser;

    // Shared between threads.
    std::atomic<double> sampleRate { 44100.0 };
    std::atomic<float> inputPeak { 0.0f };
    std::atomic<uint32_t> midiHits { 0 };        // bit per track, set on note-on
    std::atomic<int> midiChannel { 0 };
    std::array<std::atomic<int>, sampler::kNumTracks> midiNotes {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
