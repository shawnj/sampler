#include "LoopEditor.h"

LoopEditor::LoopEditor()
{
    loopToggle.setTooltip ("Off: one-shot. On: repeat the loop region.");
    addAndMakeVisible (loopToggle);

    endLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (startLabel);
    addAndMakeVisible (endLabel);
}

void LoopEditor::setTrackIndex (int index)
{
    trackIndex = index;
    repaint();
}

void LoopEditor::resized()
{
    auto area = getLocalBounds().reduced (8);
    auto bottom = area.removeFromBottom (24);

    startLabel.setBounds (bottom.removeFromLeft (80));
    endLabel.setBounds (bottom.removeFromRight (80));
    loopToggle.setBounds (bottom.withSizeKeepingCentre (80, 24));

    area.removeFromBottom (4);
    waveformArea = area;
}

void LoopEditor::paint (juce::Graphics& g)
{
    const auto bg = findColour (juce::ResizableWindow::backgroundColourId);

    g.setColour (bg.brighter (0.06f));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);

    const auto wave = waveformArea.toFloat();
    g.setColour (bg.darker (0.35f));
    g.fillRect (wave);

    // Centre line and placeholder text until a sample is loaded.
    g.setColour (juce::Colours::white.withAlpha (0.15f));
    g.drawHorizontalLine ((int) wave.getCentreY(), wave.getX(), wave.getRight());

    g.setColour (juce::Colours::white.withAlpha (0.5f));
    g.setFont (juce::FontOptions (15.0f));
    g.drawText ("Track " + juce::String (trackIndex + 1) + ": no sample loaded. Use Load to import a WAV or AIFF file.",
                waveformArea, juce::Justification::centred);

    // Start and end markers at the edges.
    const auto markerColour = juce::Colour (0xff4da3ff);
    g.setColour (markerColour);
    g.fillRect (juce::Rectangle<float> (wave.getX(), wave.getY(), 2.0f, wave.getHeight()));
    g.fillRect (juce::Rectangle<float> (wave.getRight() - 2.0f, wave.getY(), 2.0f, wave.getHeight()));
}
