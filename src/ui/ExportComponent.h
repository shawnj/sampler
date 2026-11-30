#pragma once

#include "engine/PatternExporter.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

// Contents of the Export window: file format, bit depth, sample rate, length
// (one full pattern cycle or a number of bars), and whether to also write a
// file per track (stems) and let the last hits ring out.
//
// The summary line reads the live pattern through getPattern, so it stays
// right while lanes are edited with the window open.
class ExportComponent final : public juce::Component,
                              private juce::Timer
{
public:
    ExportComponent (const exporter::Options& initial, std::function<exporter::Pattern()> getPattern);

    void resized() override;
    void paint (juce::Graphics& g) override;

    exporter::Options getOptions() const;

    // Export... was clicked with these options.
    std::function<void (const exporter::Options&)> onExport;
    std::function<void()> onCancel;

    static constexpr int preferredWidth = 460;
    static constexpr int preferredHeight = 370;

private:
    void timerCallback() override { updateSummary(); }
    void formatChanged();
    void updateSummary();

    std::function<exporter::Pattern()> getPattern;

    juce::Label formatLabel { {}, "Format" };
    juce::ComboBox formatBox;
    juce::Label bitDepthLabel { {}, "Bit depth" };
    juce::ComboBox bitDepthBox;
    juce::Label sampleRateLabel { {}, "Sample rate" };
    juce::ComboBox sampleRateBox;

    juce::Label lengthLabel { {}, "Length" };
    juce::ToggleButton cycleButton { "One full pattern cycle" };
    juce::ToggleButton barsButton { "Bars:" };
    juce::Slider barsSlider { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };

    juce::ToggleButton stemsButton { "Also export each track as its own file (stems)" };
    juce::ToggleButton ringOutButton { "Let the last hits ring out (the file will not loop cleanly)" };

    juce::Label summary;
    juce::TextButton exportButton { "Export..." };
    juce::TextButton cancelButton { "Cancel" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ExportComponent)
};
