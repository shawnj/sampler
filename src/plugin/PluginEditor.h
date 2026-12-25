#pragma once

#include "PluginProcessor.h"
#include "ui/SamplerView.h"

// The plugin's window: the sampler view, scaled to whatever size the host or
// the user gives it.
class SamplerEditor final : public juce::AudioProcessorEditor,
                            private juce::Timer
{
public:
    explicit SamplerEditor (SamplerProcessor& processor);
    ~SamplerEditor() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override { sampler.tellHostAboutEdits(); }
    void openSettings();

    SamplerProcessor& sampler;
    SamplerView view;
    juce::TooltipWindow tooltips { this };
    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplerEditor)
};
