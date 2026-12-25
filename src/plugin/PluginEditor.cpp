#include "PluginEditor.h"

#include "ui/MidiMapEditor.h"

namespace
{
constexpr double minScale = 0.6, maxScale = 2.0;

// Settings that belong to this copy of the plugin. The host has the rest
// (audio device, sample rate, MIDI inputs).
class PluginSettings final : public juce::Component
{
public:
    explicit PluginSettings (SamplerProcessor& processor) : midiMap (processor.session.getMidiMap())
    {
        midiMap.onChange = [&processor] (const sampler::MidiMap& map) { processor.session.setMidiMap (map); };
        addAndMakeVisible (midiMap);

        header.setFont (juce::FontOptions (16.0f, juce::Font::bold));
        addAndMakeVisible (header);
        note.setText ("A track on its own output leaves the main mix, so your DAW can process it separately. "
                      "Set up a DAW track that takes its input from that output.",
                      juce::dontSendNotification);
        note.setColour (juce::Label::textColourId, juce::Colours::grey);
        note.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (note);

        for (int i = 0; i < sampler::kNumTracks; ++i)
        {
            auto& toggle = outputs[(size_t) i];
            toggle.setButtonText (processor.session.getDisplayName (i));
            toggle.setToggleState (processor.hasOwnOutput (i), juce::dontSendNotification);
            toggle.onClick = [&processor, &toggle, i] { processor.setOwnOutput (i, toggle.getToggleState()); };
            addAndMakeVisible (toggle);
        }

        setSize (440, 12 + MidiMapEditor::preferredHeight + 12 + 32 + 56 + 3 * 32 + 12);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (12);
        midiMap.setBounds (area.removeFromTop (MidiMapEditor::preferredHeight));
        area.removeFromTop (12);
        header.setBounds (area.removeFromTop (32));
        note.setBounds (area.removeFromTop (56));

        for (size_t row = 0; row < outputs.size() / 2; ++row)
        {
            auto r = area.removeFromTop (32);
            outputs[row * 2].setBounds (r.removeFromLeft (r.getWidth() / 2));
            outputs[row * 2 + 1].setBounds (r);
        }
    }

private:
    MidiMapEditor midiMap;
    juce::Label header { {}, "Separate outputs" }, note;
    std::array<juce::ToggleButton, sampler::kNumTracks> outputs;
};
} // namespace

SamplerEditor::SamplerEditor (SamplerProcessor& p)
    : AudioProcessorEditor (p), sampler (p), view (p.session, p.settings, SamplerView::Mode::plugin)
{
    view.onSettings = [this] { openSettings(); };
    addAndMakeVisible (view);

    const int saved = sampler.editorWidth.load(); // read first: every resize below stores it
    constexpr int w = SamplerView::defaultWidth, h = SamplerView::defaultHeight;
    setResizable (true, true);
    getConstrainer()->setFixedAspectRatio ((double) w / h);
    setResizeLimits (juce::roundToInt (w * minScale), juce::roundToInt (h * minScale),
                     juce::roundToInt (w * maxScale), juce::roundToInt (h * maxScale));

    const int width = saved > 0 ? juce::jlimit (juce::roundToInt (w * minScale), juce::roundToInt (w * maxScale), saved) : w;
    setSize (width, juce::roundToInt ((double) width * h / w));
    startTimerHz (30);
}

SamplerEditor::~SamplerEditor()
{
    stopTimer();
    if (settingsWindow != nullptr)
        delete settingsWindow.getComponent();

    // Whatever was edited since the last tick, and any gesture still open.
    sampler.tellHostAboutEdits (true);
}

void SamplerEditor::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
}

void SamplerEditor::resized()
{
    // The view keeps its own size and is scaled, so everything stays in proportion.
    view.setTransform (juce::AffineTransform::scale ((float) getWidth() / (float) SamplerView::defaultWidth));
    sampler.editorWidth = getWidth();
}

void SamplerEditor::openSettings()
{
    if (settingsWindow != nullptr)
    {
        settingsWindow->toFront (true);
        return;
    }

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (new PluginSettings (sampler));
    options.dialogTitle = "Sampler Settings";
    options.dialogBackgroundColour = getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.componentToCentreAround = this;
    settingsWindow = options.launchAsync();
}
