#pragma once

#include "engine/SamplerEngine.h"
#include "ui/KnobLook.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

// Waveform and marker editor for the selected track.
//
// Start/End (blue) set what plays. In Loop mode, Loop Start/Loop End (orange)
// set the region that repeats; the shaded area is the loop. Drag a marker to
// move it. A white line shows the play position. Under the toolbar sit the
// track's sound controls: pitch (semitones + fine cents), the filter
// (type, cutoff, resonance), the amplitude envelope (attack, decay, sustain,
// release) and Stretch to BPM (on/off and how many beats the
// sample lasts).
class LoopEditor final : public juce::Component
{
public:
    explicit LoopEditor (SamplerEngine& engine);

    void setTrackIndex (int index);
    int getTrackIndex() const { return trackIndex; }
    void setTrackName (const juce::String& name) { trackName = name; repaint(); }

    // Re-read the track's sample (after a load).
    void sampleChanged();

    // Shows the track's pitch, filter, envelope and stretch as they are now.
    void refreshSoundControls();

    // Called by the UI timer to move the play cursor.
    void updatePlayPosition();

    // The project tempo changed (Stretch to BPM info shows the new ratio).
    void tempoChanged() { updateStretchInfo(); }

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseEnter (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent& e) override;

    std::function<void()> onPreview;

private:
    enum class Marker { none, start, end, loopStart, loopEnd };

    void rebuildPeaks();
    void pitchChanged();
    void filterChanged();
    void envelopeChanged();
    void stretchChanged (bool guessBeats);
    void updateStretchInfo();
    void updateKnobCaptions (const juce::Component* leaving = nullptr);
    void updateLabels();
    float frameToX (double frame) const;
    double xToFrame (float x) const;
    Marker markerAt (juce::Point<float> p) const;
    juce::String formatTime (double frames) const;

    SamplerEngine& engine;
    int trackIndex = 0;
    juce::String trackName { "Track 1" };

    std::shared_ptr<const SampleData> sample;
    std::vector<std::pair<float, float>> peaks; // min/max per pixel column
    double playPosition = -1.0;

    Marker dragging = Marker::none;

    juce::ToggleButton loopToggle { "Loop" };
    juce::TextButton previewButton { "Preview" };
    juce::Label startLabel, endLabel, fileLabel;

    using Knob = juce::Slider;
    KnobLook knobLook; // declared before the knobs so it outlives them
    Knob semitoneKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    Knob centsKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    Knob cutoffKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    Knob resonanceKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    Knob attackKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    Knob decayKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    Knob sustainKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    Knob releaseKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    juce::ComboBox filterTypeBox;
    juce::ToggleButton stretchToggle { "Stretch to BPM" };
    juce::ComboBox beatsBox;
    juce::Label stretchInfo;
    juce::Label semitoneLabel { {}, "Pitch" }, centsLabel { {}, "Fine" }, filterLabel { {}, "Filter" },
        cutoffLabel { {}, "Cutoff" }, resonanceLabel { {}, "Res" }, stretchLabel { {}, "Tempo" },
        beatsLabel { {}, "Sample length" }, attackLabel { {}, "Attack" }, decayLabel { {}, "Decay" },
        sustainLabel { {}, "Sustain" }, releaseLabel { {}, "Release" };

    juce::Rectangle<int> waveformArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LoopEditor)
};
