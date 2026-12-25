#include "LaneRow.h"

#include "PatternBars.h"
#include "project/Project.h"

namespace
{
const juce::Colour stepOnColour { 0xff5ac8fa };
const juce::Colour selectedColour { 0xff4da3ff };
} // namespace

LaneRow::LaneRow (int trackIndex) : track (trackIndex)
{
    // Track name: double-click to rename. A single click still selects the lane.
    nameLabel.setText (project::displayTrackName (track, {}), juce::dontSendNotification);
    nameLabel.setMinimumHorizontalScale (0.6f);
    nameLabel.setFont (juce::FontOptions (13.0f));
    nameLabel.setEditable (false, true, false);
    nameLabel.setTooltip ("Double-click to rename this track");
    nameLabel.addMouseListener (this, false);
    nameLabel.onEditorShow = [this]
    {
        if (auto* editor = nameLabel.getCurrentTextEditor())
        {
            editor->setInputRestrictions (project::maxTrackNameLength);
            editor->selectAll();
        }
    };
    nameLabel.onTextChange = [this]
    {
        setTrackName (nameLabel.getText());
        if (onNameChanged)
            onNameChanged (track, customName);
    };
    addAndMakeVisible (nameLabel);

    sampleLabel.setInterceptsMouseClicks (false, false);
    sampleLabel.setMinimumHorizontalScale (0.6f);
    sampleLabel.setFont (juce::FontOptions (11.0f));
    sampleLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.55f));
    addAndMakeVisible (sampleLabel);
    addAndMakeVisible (grid);

    noteValueBox.addItem ("4ths", (int) sampler::NoteValue::quarter);
    noteValueBox.addItem ("8ths", (int) sampler::NoteValue::eighth);
    noteValueBox.addItem ("16ths", (int) sampler::NoteValue::sixteenth);
    noteValueBox.setTooltip ("Note value of one step in this lane");
    noteValueBox.onChange = [this] { setNoteValue ((sampler::NoteValue) noteValueBox.getSelectedId()); };
    addAndMakeVisible (noteValueBox);

    barsBox.addItem ("1 bar", 1);
    barsBox.addItem ("2 bars", 2);
    barsBox.setTextWhenNothingSelected ("Custom");
    barsBox.setTooltip ("Pattern length: 1 or 2 bars. Shows Custom when the step count is set by hand.");
    barsBox.onChange = [this]
    {
        if (const int bars = barsBox.getSelectedId(); bars != sampler::kCustomBars)
            setBars (bars);
    };
    addAndMakeVisible (barsBox);

    stepsSlider.setRange (sampler::kMinSteps, sampler::kMaxSteps, 1.0);
    stepsSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 36, 22);
    stepsSlider.setTooltip ("Number of steps in this lane");
    stepsSlider.onValueChange = [this] { setNumSteps ((int) stepsSlider.getValue()); };
    addAndMakeVisible (stepsSlider);

    muteButton.setClickingTogglesState (true);
    muteButton.setTooltip ("Mute this lane");
    muteButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffc8a137));
    muteButton.onClick = [this]
    {
        if (onMuteChanged)
            onMuteChanged (track, muteButton.getToggleState());
        grid.repaint();
    };
    addAndMakeVisible (muteButton);

    soloButton.setClickingTogglesState (true);
    soloButton.setTooltip ("Solo this lane: while any lane is soloed, only soloed lanes play");
    soloButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff3aa676));
    soloButton.onClick = [this]
    {
        if (onSoloChanged)
            onSoloChanged (track, soloButton.getToggleState());
    };
    addAndMakeVisible (soloButton);

    // Volume: -inf .. +6 dB, skewed so 0 dB sits about three quarters round.
    volumeKnob.setRange (sampler::kMinVolumeDb, sampler::kMaxVolumeDb, 0.1);
    volumeKnob.setSkewFactorFromMidPoint (-12.0);
    volumeKnob.setDoubleClickReturnValue (true, sampler::kDefaultVolumeDb);
    volumeKnob.setValue (sampler::kDefaultVolumeDb, juce::dontSendNotification);
    volumeKnob.textFromValueFunction = [] (double db)
    {
        return db <= sampler::kMinVolumeDb ? juce::String ("-inf dB")
                                            : (db > 0.0 ? "+" : "") + juce::String (db, 1) + " dB";
    };
    volumeKnob.setTooltip ("Track volume (double-click for 0 dB)");
    volumeKnob.setColour (juce::Slider::rotarySliderFillColourId, stepOnColour);
    volumeKnob.onValueChange = [this] { mixChanged(); updateKnobCaptions(); };
    volumeKnob.onDragEnd = [this] { updateKnobCaptions(); };
    volumeKnob.addMouseListener (this, false);
    volumeKnob.setLookAndFeel (&knobLook);
    addAndMakeVisible (volumeKnob);

    // Pan: hard left .. hard right, constant power.
    panKnob.setRange (-1.0, 1.0, 0.01);
    panKnob.setDoubleClickReturnValue (true, 0.0);
    panKnob.setValue (0.0, juce::dontSendNotification);
    panKnob.textFromValueFunction = [] (double pan)
    {
        const int amount = juce::roundToInt (std::abs (pan) * 100.0);
        return amount == 0 ? juce::String ("C") : (pan < 0.0 ? "L" : "R") + juce::String (amount);
    };
    panKnob.setTooltip ("Track pan (double-click to centre)");
    panKnob.setColour (juce::Slider::rotarySliderFillColourId, stepOnColour);
    panKnob.onValueChange = [this] { mixChanged(); updateKnobCaptions(); };
    panKnob.onDragEnd = [this] { updateKnobCaptions(); };
    panKnob.addMouseListener (this, false);
    panKnob.setLookAndFeel (&knobLook);
    addAndMakeVisible (panKnob);

    // Captions under the knobs: "Vol" / "Pan", or the value while the mouse is
    // over the knob or dragging it.
    for (auto* label : { &volumeLabel, &panLabel })
    {
        label->setFont (juce::FontOptions (10.0f));
        label->setJustificationType (juce::Justification::centred);
        label->setBorderSize ({});
        label->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.6f));
        label->setInterceptsMouseClicks (false, false);
        addAndMakeVisible (*label);
    }

    // Default: one bar of 16ths.
    noteValueBox.setSelectedId ((int) noteValue, juce::dontSendNotification);
    setNumSteps (sampler::stepsPerBar (noteValue));
}

void LaneRow::setState (sampler::NoteValue nv, int numSteps, uint32_t stepMask, bool muted,
                        float volumeDb, float pan, bool soloed)
{
    setMix (muted, soloed, volumeDb, pan);

    noteValue = nv;
    noteValueBox.setSelectedId ((int) nv, juce::dontSendNotification);

    numSteps = sampler::clampSteps (numSteps);
    steps.assign ((size_t) numSteps, false);
    for (int i = 0; i < numSteps; ++i)
        steps[(size_t) i] = (stepMask & (1u << (unsigned) i)) != 0;
    stepsSlider.setValue (numSteps, juce::dontSendNotification);
    updateBarsBox();

    grid.repaint();
}

void LaneRow::setMix (bool muted, bool soloed, float volumeDb, float pan)
{
    if (! volumeKnob.isMouseButtonDown())
        volumeKnob.setValue (sampler::clampVolumeDb (volumeDb), juce::dontSendNotification);
    if (! panKnob.isMouseButtonDown())
        panKnob.setValue (sampler::clampPan (pan), juce::dontSendNotification);

    if (muted != muteButton.getToggleState())
    {
        muteButton.setToggleState (muted, juce::dontSendNotification);
        grid.repaint();
    }
    soloButton.setToggleState (soloed, juce::dontSendNotification);
}

void LaneRow::setNoteValue (sampler::NoteValue nv)
{
    if (nv == noteValue)
        return;

    // Keep the lane's length in bars: 2 bars of 16ths become 2 bars of 8ths.
    // A custom length goes back to one bar.
    const int bars = juce::jmax (1, sampler::barsForSteps (getNumSteps(), noteValue));
    noteValue = nv;
    setNumSteps (sampler::stepsForBars (bars, nv));
}

void LaneRow::setBars (int bars)
{
    if (bars == getBars())
        return;

    const auto p = sampler::setLaneBars (getNumSteps(), getStepMask(), noteValue, bars);
    steps.assign ((size_t) p.numSteps, false);
    for (int i = 0; i < p.numSteps; ++i)
        steps[(size_t) i] = (p.stepMask & (1u << (unsigned) i)) != 0;
    stepsSlider.setValue (p.numSteps, juce::dontSendNotification);
    updateBarsBox();
    patternChanged();
}

int LaneRow::getBars() const
{
    return sampler::barsForSteps (getNumSteps(), noteValue);
}

void LaneRow::updateBarsBox()
{
    barsBox.setSelectedId (getBars(), juce::dontSendNotification); // 0 shows "Custom"
}

void LaneRow::setNumSteps (int n)
{
    n = sampler::clampSteps (n);
    steps.resize ((size_t) n, false);
    stepsSlider.setValue (n, juce::dontSendNotification);
    updateBarsBox();
    patternChanged();
}

void LaneRow::patternChanged()
{
    grid.repaint();
    if (onPatternChanged)
        onPatternChanged (track);
}

void LaneRow::mixChanged()
{
    if (onMixChanged)
        onMixChanged (track, (float) volumeKnob.getValue(), (float) panKnob.getValue());
}

uint32_t LaneRow::getStepMask() const
{
    uint32_t mask = 0;
    for (size_t i = 0; i < steps.size() && i < 32; ++i)
        if (steps[i])
            mask |= 1u << (unsigned) i;
    return mask;
}

void LaneRow::setSampleName (const juce::String& name)
{
    sampleLabel.setText (name, juce::dontSendNotification);
    sampleLabel.setTooltip (name);
}

void LaneRow::setTrackName (const juce::String& name)
{
    customName = project::customTrackName (track, name);
    nameLabel.setText (project::displayTrackName (track, customName), juce::dontSendNotification);
}

void LaneRow::updateKnobCaptions (const juce::Component* leaving)
{
    auto caption = [leaving] (juce::Slider& knob, juce::Label& label, const char* name)
    {
        const bool showValue = knob.isMouseButtonDown() || (&knob != leaving && knob.isMouseOver());
        label.setText (showValue ? knob.getTextFromValue (knob.getValue()) : juce::String (name),
                       juce::dontSendNotification);
    };
    caption (volumeKnob, volumeLabel, "Vol");
    caption (panKnob, panLabel, "Pan");
}

void LaneRow::mouseEnter (const juce::MouseEvent&) { updateKnobCaptions(); }
void LaneRow::mouseExit (const juce::MouseEvent& e) { updateKnobCaptions (e.eventComponent); }
void LaneRow::mouseUp (const juce::MouseEvent&) { updateKnobCaptions(); }

void LaneRow::setSelected (bool shouldBeSelected)
{
    if (selected != shouldBeSelected)
    {
        selected = shouldBeSelected;
        repaint();
    }
}

void LaneRow::setPlayheadStep (int step)
{
    if (playhead != step)
    {
        playhead = step;
        grid.repaint();
    }
}

void LaneRow::flash()
{
    flashAlpha = 1.0f;
    repaint();

    // Fade out over ~200 ms.
    juce::Component::SafePointer<LaneRow> safe (this);
    for (int i = 1; i <= 5; ++i)
        juce::Timer::callAfterDelay (40 * i, [safe, i]
        {
            if (safe != nullptr)
            {
                safe->flashAlpha = 1.0f - (float) i / 5.0f;
                safe->repaint();
            }
        });
}

void LaneRow::setSilencedBySolo (bool silenced)
{
    if (silenced == silencedBySolo)
        return;
    silencedBySolo = silenced;
    grid.repaint();
}

void LaneRow::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat().reduced (1.0f);
    const auto bg = findColour (juce::ResizableWindow::backgroundColourId);

    g.setColour (bg.brighter (0.06f));
    g.fillRoundedRectangle (bounds, 5.0f);

    if (flashAlpha > 0.0f)
    {
        g.setColour (stepOnColour.withAlpha (0.25f * flashAlpha));
        g.fillRoundedRectangle (bounds, 5.0f);
    }

    g.setColour (selected ? selectedColour : juce::Colours::white.withAlpha (0.2f));
    g.drawRoundedRectangle (bounds, 5.0f, selected ? 2.0f : 1.0f);
}

void LaneRow::resized()
{
    auto area = getLocalBounds().reduced (8, 6);

    auto names = area.removeFromLeft (110);
    nameLabel.setBounds (names.removeFromTop (names.getHeight() / 2 + 2));
    sampleLabel.setBounds (names);
    soloButton.setBounds (area.removeFromRight (30).withSizeKeepingCentre (30, 26));
    area.removeFromRight (4);
    muteButton.setBounds (area.removeFromRight (30).withSizeKeepingCentre (30, 26));
    area.removeFromRight (4);
    // Each knob sits above its caption.
    auto layoutKnob = [&area] (juce::Slider& knob, juce::Label& label)
    {
        auto column = area.removeFromRight (50);
        label.setBounds (column.removeFromBottom (11));
        knob.setBounds (column);
    };
    layoutKnob (panKnob, panLabel);
    layoutKnob (volumeKnob, volumeLabel);
    area.removeFromRight (6);
    stepsSlider.setBounds (area.removeFromRight (92).withSizeKeepingCentre (92, 26));
    area.removeFromRight (6);
    barsBox.setBounds (area.removeFromRight (82).withSizeKeepingCentre (82, 24));
    area.removeFromRight (6);
    noteValueBox.setBounds (area.removeFromRight (72).withSizeKeepingCentre (72, 24));
    area.removeFromRight (10);
    grid.setBounds (area);
}

void LaneRow::mouseDown (const juce::MouseEvent&)
{
    if (onSelect)
        onSelect (track);
}

// ---------------------------------------------------------------------------

int LaneRow::StepGrid::stepAt (juce::Point<int> p) const
{
    const int n = lane.getNumSteps();
    if (n == 0 || getWidth() <= 0 || ! getLocalBounds().contains (p))
        return -1;

    return juce::jlimit (0, n - 1, p.x * n / getWidth());
}

void LaneRow::StepGrid::mouseDown (const juce::MouseEvent& e)
{
    if (lane.onSelect)
        lane.onSelect (lane.track);

    const int step = stepAt (e.getPosition());
    if (step < 0)
        return;

    // Click toggles; dragging paints the same value across steps.
    paintValue = ! lane.steps[(size_t) step];
    lane.steps[(size_t) step] = paintValue;
    lastStep = step;
    lane.patternChanged();
}

void LaneRow::StepGrid::mouseDrag (const juce::MouseEvent& e)
{
    const int step = stepAt (e.getPosition());
    if (step < 0 || step == lastStep)
        return;

    lane.steps[(size_t) step] = paintValue;
    lastStep = step;
    lane.patternChanged();
}

void LaneRow::StepGrid::paint (juce::Graphics& g)
{
    const int n = lane.getNumSteps();
    if (n == 0)
        return;

    const auto bounds = getLocalBounds().toFloat();
    const float cellW = bounds.getWidth() / (float) n;
    const int stepsPerBar = sampler::stepsPerBar (lane.noteValue);
    const int stepsPerBeat = stepsPerBar / 4;

    // A line at the start of each bar after the first, so 2-bar patterns
    // read as two groups of four beats.
    g.setColour (juce::Colours::white.withAlpha (0.45f));
    for (int i = stepsPerBar; i < n; i += stepsPerBar)
    {
        const float x = std::round (bounds.getX() + (float) i * cellW);
        g.fillRect (juce::Rectangle<float> (x - 1.0f, bounds.getY() + 1.0f, 2.0f, bounds.getHeight() - 2.0f));
    }

    for (int i = 0; i < n; ++i)
    {
        auto cell = juce::Rectangle<float> (bounds.getX() + (float) i * cellW, bounds.getY(), cellW, bounds.getHeight())
                        .reduced (juce::jmin (3.0f, cellW * 0.12f), 3.0f);

        const bool onBeat = i % stepsPerBeat == 0;
        const auto off = juce::Colours::white.withAlpha (onBeat ? 0.16f : 0.08f);

        const auto on = (lane.muteButton.getToggleState() || lane.silencedBySolo) ? stepOnColour.withAlpha (0.35f) : stepOnColour;
        g.setColour (lane.steps[(size_t) i] ? on : off);
        g.fillRoundedRectangle (cell, 4.0f);

        if (i == lane.playhead)
        {
            g.setColour (juce::Colours::white.withAlpha (0.8f));
            g.drawRoundedRectangle (cell, 4.0f, 2.0f);
        }
    }
}
