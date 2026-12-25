#pragma once

#include "MidiMap.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>

// The MIDI channel and the note that triggers each track.
class MidiMapEditor final : public juce::Component
{
public:
    explicit MidiMapEditor (const sampler::MidiMap& initial);

    void resized() override;

    std::function<void (const sampler::MidiMap&)> onChange;

    static constexpr int rowHeight = 26, rowGap = 6;
    static constexpr int preferredHeight = (rowHeight + rowGap) * (2 + sampler::kNumTracks);

private:
    void edited();

    juce::Label header { {}, "MIDI note mapping" };
    juce::Label channelLabel { {}, "Channel" };
    juce::ComboBox channelBox;
    std::array<juce::Label, sampler::kNumTracks> noteLabels;
    std::array<juce::ComboBox, sampler::kNumTracks> noteBoxes;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiMapEditor)
};
