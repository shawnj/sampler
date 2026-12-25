#pragma once

#include "AppSettings.h"
#include "engine/Recorder.h"
#include "session/SamplerSession.h"
#include "ui/SamplerView.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <atomic>
#include <memory>

// The app's window content: the sampler view, plus what only the app has. It
// owns the audio device and MIDI input, records, and opens Settings.
//
// The audio callback advances the step sequencer, renders the sampler engine
// with the steps at exact frames, and meters the input.
class MainComponent final : public juce::Component,
                            private juce::AudioIODeviceCallback,
                            private juce::MidiInputCallback,
                            private juce::ChangeListener,
                            private juce::Timer
{
public:
    MainComponent();
    ~MainComponent() override;

    void loadFilesIntoTracks (const juce::StringArray& files) { view.loadFilesIntoTracks (files); }

    void resized() override;
    bool keyPressed (const juce::KeyPress& key) override;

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

    void openSettings();
    void startRecording();
    void stopRecording();

    AppSettings settings;
    juce::AudioDeviceManager deviceManager;
    SamplerSession session;
    Recorder recorder;
    int recordingTrack = 0;

    SamplerView view { session, settings, SamplerView::Mode::app };
    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;

    // Shared between threads.
    std::atomic<double> sampleRate { 44100.0 };
    std::atomic<float> inputPeak { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
