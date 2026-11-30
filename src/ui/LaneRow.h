#pragma once

#include "Timing.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

// One drum-player lane: the track name, a row of step cells, the lane's note
// value (1/4, 1/8, 1/16) and its step count.
class LaneRow final : public juce::Component
{
public:
    explicit LaneRow (int trackIndex);

    void setSelected (bool selected);
    void setPlayheadStep (int step); // -1 hides the playhead
    void flash();                    // brief highlight, e.g. on MIDI note-on
    void setSampleName (const juce::String& name);

    sampler::NoteValue getNoteValue() const { return noteValue; }
    int getNumSteps() const { return (int) steps.size(); }
    bool isStepOn (int step) const { return steps[(size_t) step]; }
    uint32_t getStepMask() const;
    bool isMuted() const { return muteButton.getToggleState(); }

    // Replaces the whole lane (used when opening a project).
    void setState (sampler::NoteValue nv, int numSteps, uint32_t stepMask, bool muted);

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent& e) override;
    std::function<void (int trackIndex)> onSelect;
    std::function<void (int trackIndex)> onPatternChanged;
    std::function<void (int trackIndex, bool muted)> onMuteChanged;

private:
    class StepGrid final : public juce::Component
    {
    public:
        explicit StepGrid (LaneRow& owner) : lane (owner) {}
        void paint (juce::Graphics& g) override;
        void mouseDown (const juce::MouseEvent& e) override;
        void mouseDrag (const juce::MouseEvent& e) override;

    private:
        int stepAt (juce::Point<int> p) const;
        LaneRow& lane;
        bool paintValue = true;
        int lastStep = -1;
    };

    void setNumSteps (int n);
    void setNoteValue (sampler::NoteValue nv);
    void patternChanged();

    const int track;
    bool selected = false;
    int playhead = -1;
    float flashAlpha = 0.0f;

    sampler::NoteValue noteValue = sampler::NoteValue::sixteenth;
    std::vector<bool> steps;

    juce::Label nameLabel;
    StepGrid grid { *this };
    juce::ComboBox noteValueBox;
    juce::TextButton muteButton { "M" };
    juce::Slider stepsSlider { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LaneRow)
};
