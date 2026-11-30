#pragma once

#include "engine/SamplerEngine.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

// Waveform and marker editor for the selected track.
//
// Start/End (blue) set what plays. In Loop mode, Loop Start/Loop End (orange)
// set the region that repeats; the shaded area is the loop. Drag a marker to
// move it. A white line shows the play position.
class LoopEditor final : public juce::Component
{
public:
    explicit LoopEditor (SamplerEngine& engine);

    void setTrackIndex (int index);
    int getTrackIndex() const { return trackIndex; }
    void setTrackName (const juce::String& name) { trackName = name; repaint(); }

    // Re-read the track's sample (after a load).
    void sampleChanged();

    // Called by the UI timer to move the play cursor.
    void updatePlayPosition();

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;

    std::function<void()> onPreview;

private:
    enum class Marker { none, start, end, loopStart, loopEnd };

    void rebuildPeaks();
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

    juce::Rectangle<int> waveformArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LoopEditor)
};
