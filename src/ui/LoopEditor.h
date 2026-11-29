#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// Loop editor for the selected track. In v0.1 this is the empty frame with
// the Start/End markers and the one-shot/loop toggle; v0.2 draws the loaded
// waveform and makes the markers draggable.
class LoopEditor final : public juce::Component
{
public:
    LoopEditor();

    void setTrackIndex (int index);

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    int trackIndex = 0;

    juce::ToggleButton loopToggle { "Loop" };
    juce::Label startLabel { {}, "Start" };
    juce::Label endLabel { {}, "End" };

    juce::Rectangle<int> waveformArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LoopEditor)
};
