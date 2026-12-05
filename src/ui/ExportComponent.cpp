#include "ExportComponent.h"

namespace
{
constexpr double sampleRates[] { 44100.0, 48000.0, 88200.0, 96000.0 };

juce::String barsText (int64_t sixteenths)
{
    const auto bars = (double) sixteenths / (double) sampler::kSixteenthsPerBar;
    const auto text = sixteenths % sampler::kSixteenthsPerBar == 0 ? juce::String ((int) bars) : juce::String (bars, 2);
    return text + (juce::approximatelyEqual (bars, 1.0) ? " bar" : " bars");
}
} // namespace

ExportComponent::ExportComponent (const exporter::Options& initial, std::function<exporter::Pattern()> patternSource)
    : getPattern (std::move (patternSource))
{
    formatBox.addItem ("WAV", 1);
    formatBox.addItem ("AIFF", 2);
    formatBox.setSelectedId (initial.format == exporter::Format::aiff ? 2 : 1, juce::dontSendNotification);
    formatBox.onChange = [this] { formatChanged(); };

    formatChanged();
    bitDepthBox.setSelectedId (initial.bitDepth, juce::dontSendNotification);
    if (bitDepthBox.getSelectedId() == 0)
        bitDepthBox.setSelectedId (24, juce::dontSendNotification);

    for (int i = 0; i < (int) std::size (sampleRates); ++i)
    {
        sampleRateBox.addItem (juce::String (sampleRates[i] / 1000.0, 1) + " kHz", i + 1);
        if (juce::approximatelyEqual (sampleRates[i], initial.sampleRate))
            sampleRateBox.setSelectedId (i + 1, juce::dontSendNotification);
    }
    if (sampleRateBox.getSelectedId() == 0)
        sampleRateBox.setSelectedId (2, juce::dontSendNotification); // 48 kHz
    sampleRateBox.onChange = [this] { updateSummary(); };

    cycleButton.setRadioGroupId (2001);
    barsButton.setRadioGroupId (2001);
    cycleButton.setTooltip ("Until every lane is back at its first step, so the file loops seamlessly");
    (initial.bars > 0 ? barsButton : cycleButton).setToggleState (true, juce::dontSendNotification);
    cycleButton.onClick = [this] { updateSummary(); };
    barsButton.onClick = [this] { updateSummary(); };

    barsSlider.setRange (1, sampler::kMaxExportBars, 1);
    barsSlider.setValue (initial.bars > 0 ? initial.bars : 4, juce::dontSendNotification);
    barsSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 44, 24);
    barsSlider.onValueChange = [this]
    {
        barsButton.setToggleState (true, juce::dontSendNotification);
        updateSummary();
    };

    stemsButton.setToggleState (initial.stems, juce::dontSendNotification);
    stemsButton.setTooltip ("Writes the mix plus one file per track that plays, named after the track");
    stemsButton.onClick = [this] { updateSummary(); };
    ringOutButton.setToggleState (initial.ringOut, juce::dontSendNotification);
    ringOutButton.setTooltip ("Keeps rendering after the last step until the sounds end (up to 10 seconds)");
    ringOutButton.onClick = [this] { updateSummary(); };

    summary.setJustificationType (juce::Justification::topLeft);
    summary.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.7f));

    exportButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2e6fb5));
    exportButton.onClick = [this] { if (onExport) onExport (getOptions()); };
    cancelButton.onClick = [this] { if (onCancel) onCancel(); };

    for (auto* c : std::initializer_list<juce::Component*> { &formatLabel, &formatBox, &bitDepthLabel, &bitDepthBox,
                                                              &sampleRateLabel, &sampleRateBox, &lengthLabel, &cycleButton,
                                                              &barsButton, &barsSlider, &stemsButton, &ringOutButton,
                                                              &summary, &exportButton, &cancelButton })
        addAndMakeVisible (c);

    updateSummary();
    startTimerHz (2);
}

void ExportComponent::formatChanged()
{
    const auto format = formatBox.getSelectedId() == 2 ? exporter::Format::aiff : exporter::Format::wav;
    const auto previous = bitDepthBox.getSelectedId();

    bitDepthBox.clear (juce::dontSendNotification);
    for (auto bits : exporter::bitDepthsFor (format))
        bitDepthBox.addItem (bits == 32 && format == exporter::Format::wav ? "32-bit float" : juce::String (bits) + "-bit", bits);

    bitDepthBox.setSelectedId (previous != 0 ? previous : 24, juce::dontSendNotification);
    updateSummary();
}

exporter::Options ExportComponent::getOptions() const
{
    exporter::Options o;
    o.format = formatBox.getSelectedId() == 2 ? exporter::Format::aiff : exporter::Format::wav;
    o.bitDepth = juce::jmax (16, bitDepthBox.getSelectedId());
    o.sampleRate = sampleRates[(size_t) juce::jlimit (0, (int) std::size (sampleRates) - 1, sampleRateBox.getSelectedId() - 1)];
    o.bars = barsButton.getToggleState() ? sampler::clampExportBars ((int) barsSlider.getValue()) : 0;
    o.stems = stemsButton.getToggleState();
    o.ringOut = ringOutButton.getToggleState();
    return o;
}

void ExportComponent::updateSummary()
{
    if (! getPattern)
        return;

    const auto pattern = getPattern();
    const auto options = getOptions();

    int sounding = 0;
    for (int i = 0; i < sampler::kNumTracks; ++i)
        sounding += pattern.sounds (i) ? 1 : 0;

    const auto cycle = pattern.cycle();
    cycleButton.setButtonText ("One full pattern cycle (" + barsText (cycle.sixteenths) + (cycle.capped ? ", the most allowed)" : ")"));

    if (sounding == 0)
    {
        summary.setText ("Nothing plays yet: give a lane a sample and some steps, and make sure it is not muted (or left out by solo).",
                         juce::dontSendNotification);
        exportButton.setEnabled (false);
        return;
    }

    const auto sixteenths = exporter::lengthInSixteenths (pattern, options);
    const auto seconds = (double) exporter::lengthInFrames (pattern, options) / options.sampleRate;

    juce::String text = barsText (sixteenths) + " at " + juce::String (pattern.bpm, 0) + " BPM = "
                      + juce::String (seconds, 2) + " s" + (options.ringOut ? " plus the ring-out" : "") + ". ";
    text << "Stereo mix of " << sounding << (sounding == 1 ? " track" : " tracks");
    if (options.stems)
        text << ", plus " << sounding << (sounding == 1 ? " stem" : " stems");
    text << ". Volume, pan, pitch, filter, mute and solo are applied as you hear them.";

    summary.setText (text, juce::dontSendNotification);
    exportButton.setEnabled (true);
}

void ExportComponent::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
}

void ExportComponent::resized()
{
    auto area = getLocalBounds().reduced (16);
    constexpr int rowH = 26, gap = 8, labelW = 100;

    auto row = [&] { auto r = area.removeFromTop (rowH); area.removeFromTop (gap); return r; };
    auto labelled = [&] (juce::Label& label, juce::Component& control, int width)
    {
        auto r = row();
        label.setBounds (r.removeFromLeft (labelW));
        control.setBounds (r.removeFromLeft (width));
    };

    labelled (formatLabel, formatBox, 140);
    labelled (bitDepthLabel, bitDepthBox, 140);
    labelled (sampleRateLabel, sampleRateBox, 140);

    {
        auto r = row();
        lengthLabel.setBounds (r.removeFromLeft (labelW));
        cycleButton.setBounds (r);
    }
    {
        auto r = row();
        r.removeFromLeft (labelW);
        barsButton.setBounds (r.removeFromLeft (70));
        barsSlider.setBounds (r.removeFromLeft (120));
    }

    stemsButton.setBounds (row());
    ringOutButton.setBounds (row());

    auto buttons = area.removeFromBottom (30);
    exportButton.setBounds (buttons.removeFromRight (100));
    buttons.removeFromRight (8);
    cancelButton.setBounds (buttons.removeFromRight (90));
    area.removeFromBottom (6);
    summary.setBounds (area);
}
