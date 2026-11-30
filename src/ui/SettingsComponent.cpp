#include "SettingsComponent.h"

namespace
{
// MIDI note number to a name such as "C1 (36)". Uses the convention where
// middle C (60) is C3, which matches most drum machines and DAWs on macOS.
juce::String noteName (int note)
{
    return juce::MidiMessage::getMidiNoteName (note, true, true, 3) + " (" + juce::String (note) + ")";
}

void styleHeader (juce::Label& label)
{
    label.setFont (juce::FontOptions (16.0f, juce::Font::bold));
}
} // namespace

SettingsComponent::SettingsComponent (juce::AudioDeviceManager& dm, AppSettings& s)
    : settings (s),
      deviceSelector (dm,
                      1, 2,  // input channels: record mono or stereo
                      2, 2,  // output channels: stereo
                      true,  // show MIDI inputs
                      false, // no MIDI output
                      true,  // show channels as stereo pairs
                      false) // always show sample rate and buffer size
{
    addAndMakeVisible (deviceSelector);

    styleHeader (recordingHeader);
    addAndMakeVisible (recordingHeader);
    addAndMakeVisible (bitDepthLabel);

    bitDepthBox.addItem ("16-bit", 16);
    bitDepthBox.addItem ("24-bit", 24);
    bitDepthBox.addItem ("32-bit float", 32);
    bitDepthBox.setSelectedId (settings.getRecordBitDepth(), juce::dontSendNotification);
    bitDepthBox.onChange = [this] { settings.setRecordBitDepth (bitDepthBox.getSelectedId()); };
    addAndMakeVisible (bitDepthBox);

    sampleRateNote.setText ("Recordings use the sample rate chosen above.", juce::dontSendNotification);
    sampleRateNote.setColour (juce::Label::textColourId, juce::Colours::grey);
    addAndMakeVisible (sampleRateNote);

    addAndMakeVisible (folderLabel);
    folderPath.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (folderPath);
    changeFolderButton.onClick = [this] { chooseRecordingsFolder(); };
    addAndMakeVisible (changeFolderButton);
    revealButton.onClick = [this]
    {
        const auto folder = settings.getRecordingsFolder();
        folder.createDirectory();
        folder.revealToUser();
    };
    addAndMakeVisible (revealButton);
    folderNote.setColour (juce::Label::textColourId, juce::Colours::orange);
    folderNote.setMinimumHorizontalScale (0.8f);
    addAndMakeVisible (folderNote);
    refreshRecordingsFolder();

    styleHeader (midiHeader);
    addAndMakeVisible (midiHeader);
    addAndMakeVisible (channelLabel);

    const auto map = settings.getMidiMap();

    channelBox.addItem ("Any", 1);
    for (int ch = 1; ch <= 16; ++ch)
        channelBox.addItem (juce::String (ch), ch + 1);
    channelBox.setSelectedId (map.channel + 1, juce::dontSendNotification);
    channelBox.onChange = [this] { midiMapEdited(); };
    addAndMakeVisible (channelBox);

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        noteLabels[(size_t) i].setText ("Track " + juce::String (i + 1), juce::dontSendNotification);
        addAndMakeVisible (noteLabels[(size_t) i]);

        auto& box = noteBoxes[(size_t) i];
        for (int note = 0; note < 128; ++note)
            box.addItem (noteName (note), note + 1);
        box.setSelectedId (map.notes[(size_t) i] + 1, juce::dontSendNotification);
        box.onChange = [this] { midiMapEdited(); };
        addAndMakeVisible (box);
    }
}

void SettingsComponent::refreshRecordingsFolder()
{
    const auto folder = settings.getRecordingsFolder();
    folderPath.setText (folder.getFullPathName(), juce::dontSendNotification);
    folderPath.setTooltip (folder.getFullPathName());

    folderNote.setText (settings.isChosenRecordingsFolderMissing()
                            ? "The folder you chose can't be found, so recordings go to the default folder for now."
                            : juce::String(),
                        juce::dontSendNotification);
}

void SettingsComponent::chooseRecordingsFolder()
{
    auto start = settings.getRecordingsFolder();
    start.createDirectory();

    folderChooser = std::make_unique<juce::FileChooser> ("Choose where to save recordings", start);
    folderChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                [safe = juce::Component::SafePointer<SettingsComponent> (this)] (const juce::FileChooser& chooser)
                                {
                                    if (safe == nullptr)
                                        return;

                                    const auto folder = chooser.getResult();
                                    if (folder == juce::File() || ! folder.isDirectory())
                                        return; // cancelled

                                    if (! folder.hasWriteAccess())
                                    {
                                        juce::AlertWindow::showMessageBoxAsync (
                                            juce::MessageBoxIconType::WarningIcon, "Can't save recordings there",
                                            "Sampler doesn't have permission to write to " + folder.getFullPathName()
                                                + ". Choose another folder.",
                                            {}, safe.getComponent());
                                        return;
                                    }

                                    safe->settings.setRecordingsFolder (folder);
                                    safe->refreshRecordingsFolder();
                                });
}

void SettingsComponent::midiMapEdited()
{
    sampler::MidiMap map;
    map.channel = juce::jmax (0, channelBox.getSelectedId() - 1);

    for (int i = 0; i < sampler::kNumTracks; ++i)
        map.notes[(size_t) i] = juce::jmax (0, noteBoxes[(size_t) i].getSelectedId() - 1);

    settings.setMidiMap (map);

    if (onMidiMapChanged)
        onMidiMapChanged (map);
}

void SettingsComponent::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
}

void SettingsComponent::resized()
{
    auto area = getLocalBounds().reduced (12);

    // The device selector sizes itself to its content; give it what remains
    // after the fixed sections below.
    constexpr int rowH = 26, gap = 6;
    const int fixedHeight = (rowH + gap) * 5 + (rowH + gap) * (2 + sampler::kNumTracks) + 12;
    deviceSelector.setBounds (area.removeFromTop (juce::jmax (260, area.getHeight() - fixedHeight)));

    area.removeFromTop (12);

    auto row = [&] { auto r = area.removeFromTop (rowH); area.removeFromTop (gap); return r; };
    auto labelled = [&] (juce::Label& label, juce::Component& control)
    {
        auto r = row();
        label.setBounds (r.removeFromLeft (140));
        control.setBounds (r.removeFromLeft (220));
    };

    recordingHeader.setBounds (row());
    labelled (bitDepthLabel, bitDepthBox);
    sampleRateNote.setBounds (row());
    {
        auto r = row();
        folderLabel.setBounds (r.removeFromLeft (140));
        revealButton.setBounds (r.removeFromRight (120));
        r.removeFromRight (gap);
        changeFolderButton.setBounds (r.removeFromRight (90));
        r.removeFromRight (gap);
        folderPath.setBounds (r);
    }
    {
        auto r = row();
        r.removeFromLeft (140);
        folderNote.setBounds (r);
    }

    midiHeader.setBounds (row());
    labelled (channelLabel, channelBox);
    for (int i = 0; i < sampler::kNumTracks; ++i)
        labelled (noteLabels[(size_t) i], noteBoxes[(size_t) i]);
}
