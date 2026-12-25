#include "MidiMapEditor.h"

#include <juce_audio_basics/juce_audio_basics.h>

namespace
{
// MIDI note number to a name such as "C1 (36)". Uses the convention where
// middle C (60) is C3, which matches most drum machines and DAWs on macOS.
juce::String noteName (int note)
{
    return juce::MidiMessage::getMidiNoteName (note, true, true, 3) + " (" + juce::String (note) + ")";
}
} // namespace

MidiMapEditor::MidiMapEditor (const sampler::MidiMap& map)
{
    header.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    addAndMakeVisible (header);
    addAndMakeVisible (channelLabel);

    channelBox.addItem ("Any", 1);
    for (int ch = 1; ch <= 16; ++ch)
        channelBox.addItem (juce::String (ch), ch + 1);
    channelBox.setSelectedId (map.channel + 1, juce::dontSendNotification);
    channelBox.onChange = [this] { edited(); };
    addAndMakeVisible (channelBox);

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        noteLabels[(size_t) i].setText ("Track " + juce::String (i + 1), juce::dontSendNotification);
        addAndMakeVisible (noteLabels[(size_t) i]);

        auto& box = noteBoxes[(size_t) i];
        for (int note = 0; note < 128; ++note)
            box.addItem (noteName (note), note + 1);
        box.setSelectedId (map.notes[(size_t) i] + 1, juce::dontSendNotification);
        box.onChange = [this] { edited(); };
        addAndMakeVisible (box);
    }
}

void MidiMapEditor::edited()
{
    sampler::MidiMap map;
    map.channel = juce::jmax (0, channelBox.getSelectedId() - 1);

    for (int i = 0; i < sampler::kNumTracks; ++i)
        map.notes[(size_t) i] = juce::jmax (0, noteBoxes[(size_t) i].getSelectedId() - 1);

    if (onChange)
        onChange (map);
}

void MidiMapEditor::resized()
{
    auto area = getLocalBounds();
    auto row = [&] { auto r = area.removeFromTop (rowHeight); area.removeFromTop (rowGap); return r; };
    auto labelled = [&] (juce::Label& label, juce::Component& control)
    {
        auto r = row();
        label.setBounds (r.removeFromLeft (140));
        control.setBounds (r.removeFromLeft (220));
    };

    header.setBounds (row());
    labelled (channelLabel, channelBox);
    for (int i = 0; i < sampler::kNumTracks; ++i)
        labelled (noteLabels[(size_t) i], noteBoxes[(size_t) i]);
}
