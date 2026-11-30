#pragma once

#include "AppSettings.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <functional>

// Contents of the Settings window: audio input/output device, input channels,
// sample rate and buffer size (via JUCE's device selector), MIDI inputs, the
// recording bit depth and folder, and the MIDI note that triggers each track.
class SettingsComponent final : public juce::Component
{
public:
    SettingsComponent (juce::AudioDeviceManager& deviceManager, AppSettings& settings);

    void resized() override;
    void paint (juce::Graphics& g) override;

    // Called after the MIDI mapping changes, so the engine can pick it up.
    std::function<void (const sampler::MidiMap&)> onMidiMapChanged;

    static constexpr int preferredWidth = 620;
    static constexpr int preferredHeight = 862;

private:
    void midiMapEdited();
    void chooseRecordingsFolder();
    void refreshRecordingsFolder();

    AppSettings& settings;

    juce::AudioDeviceSelectorComponent deviceSelector;

    juce::Label recordingHeader { {}, "Recording" };
    juce::Label bitDepthLabel { {}, "Bit depth" };
    juce::ComboBox bitDepthBox;
    juce::Label sampleRateNote;
    juce::Label folderLabel { {}, "Saved to" };
    juce::Label folderPath;
    juce::TextButton changeFolderButton { juce::CharPointer_UTF8 ("Change\xe2\x80\xa6") };
    juce::TextButton revealButton { "Show in Finder" };
    juce::Label folderNote;
    std::unique_ptr<juce::FileChooser> folderChooser;

    juce::Label midiHeader { {}, "MIDI note mapping" };
    juce::Label channelLabel { {}, "Channel" };
    juce::ComboBox channelBox;
    std::array<juce::Label, sampler::kNumTracks> noteLabels;
    std::array<juce::ComboBox, sampler::kNumTracks> noteBoxes;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SettingsComponent)
};
