#pragma once

#include "Mixer.h"
#include "Timing.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

// One drum-player lane: the track name, a row of step cells, the lane's note
// value (1/4, 1/8, 1/16), its step count, and the track's volume, pan and mute.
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
    float getVolumeDb() const { return (float) volumeKnob.getValue(); }
    float getPan() const { return (float) panKnob.getValue(); }

    // Replaces the whole lane (used when opening a project).
    void setState (sampler::NoteValue nv, int numSteps, uint32_t stepMask, bool muted,
                   float volumeDb = sampler::kDefaultVolumeDb, float pan = 0.0f);

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent& e) override;
    std::function<void (int trackIndex)> onSelect;
    std::function<void (int trackIndex)> onPatternChanged;
    std::function<void (int trackIndex, bool muted)> onMuteChanged;
    std::function<void (int trackIndex, float volumeDb, float pan)> onMixChanged;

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
    void mixChanged();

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
    juce::Slider volumeKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    juce::Slider panKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    juce::Label volumeLabel { {}, "Vol" }, panLabel { {}, "Pan" };
    juce::Slider stepsSlider { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LaneRow)
};
