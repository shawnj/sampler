#include "LoopEditor.h"

namespace
{
const juce::Colour waveColour { 0xff5ac8fa };
const juce::Colour startEndColour { 0xff4da3ff };
const juce::Colour loopColour { 0xffffa64d };
constexpr float grabDistance = 8.0f;

// Lengths offered for Stretch to BPM, in beats (quarter notes).
constexpr double beatChoices[] { 0.25, 0.5, 1.0, 2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0, 24.0, 32.0, 48.0, 64.0 };

juce::String beatsText (double beats)
{
    if (beats < 1.0)
        return "1/" + juce::String (juce::roundToInt (1.0 / beats)) + " beat";

    auto text = juce::String (beats, 0) + (juce::approximatelyEqual (beats, 1.0) ? " beat" : " beats");
    const double bars = beats / 4.0;
    if (bars >= 1.0 && juce::approximatelyEqual (bars, std::round (bars)))
        text << " (" << juce::String (juce::roundToInt (bars)) << (bars > 1.0 ? " bars)" : " bar)");
    return text;
}

// Combo box id of the choice nearest to beats.
int beatsId (double beats)
{
    int best = 0;
    for (int i = 1; i < (int) std::size (beatChoices); ++i)
        if (std::abs (std::log2 (beatChoices[i] / beats)) < std::abs (std::log2 (beatChoices[best] / beats)))
            best = i;
    return best + 1;
}
} // namespace

LoopEditor::LoopEditor (SamplerEngine& e) : engine (e)
{
    loopToggle.setTooltip ("Off: one-shot (plays Start to End once). On: plays Start to Loop End, then repeats the loop.");
    loopToggle.onClick = [this]
    {
        engine.setLooping (trackIndex, loopToggle.getToggleState());
        updateLabels();
        updateStretchInfo();
        repaint();
    };
    addAndMakeVisible (loopToggle);

    previewButton.setTooltip ("Play this track (MIDI note-off or Preview again stops a loop)");
    previewButton.onClick = [this] { if (onPreview) onPreview(); };
    addAndMakeVisible (previewButton);

    endLabel.setJustificationType (juce::Justification::centredRight);
    fileLabel.setJustificationType (juce::Justification::centredLeft);
    fileLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.6f));
    addAndMakeVisible (startLabel);
    addAndMakeVisible (endLabel);
    addAndMakeVisible (fileLabel);

    // --- Pitch and filter (same knob style as the lanes' volume and pan) ---
    auto setUpKnob = [this] (Knob& knob, double resetValue, const juce::String& tooltip)
    {
        knob.setDoubleClickReturnValue (true, resetValue);
        knob.setTooltip (tooltip);
        knob.setColour (juce::Slider::rotarySliderFillColourId, waveColour);
        knob.setLookAndFeel (&knobLook);
        // The caption shows the value while the mouse is over the knob or dragging it.
        knob.onDragEnd = [this] { updateKnobCaptions(); };
        knob.addMouseListener (this, false);
        addAndMakeVisible (knob);
    };

    semitoneKnob.setRange (-sampler::kMaxPitchSemitones, sampler::kMaxPitchSemitones, 1.0);
    semitoneKnob.textFromValueFunction = [] (double st)
    {
        const int n = juce::roundToInt (st);
        return (n > 0 ? "+" : "") + juce::String (n) + " st";
    };
    setUpKnob (semitoneKnob, 0.0, "Pitch in semitones, -24 to +24 (double-click for 0). Higher pitch also plays shorter.");
    semitoneKnob.onValueChange = [this] { pitchChanged(); updateKnobCaptions(); };

    centsKnob.setRange (-sampler::kMaxPitchCents, sampler::kMaxPitchCents, 1.0);
    centsKnob.textFromValueFunction = [] (double c)
    {
        const int n = juce::roundToInt (c);
        return (n > 0 ? "+" : "") + juce::String (n) + " ct";
    };
    setUpKnob (centsKnob, 0.0, "Fine tune in cents, -100 to +100 (double-click for 0)");
    centsKnob.onValueChange = [this] { pitchChanged(); updateKnobCaptions(); };

    // Cutoff on a log scale, so each octave gets the same knob travel.
    const auto minHz = (double) sampler::kMinCutoffHz, maxHz = (double) sampler::kMaxCutoffHz;
    cutoffKnob.setNormalisableRange ({ minHz, maxHz,
                                       [] (double lo, double hi, double p) { return lo * std::pow (hi / lo, p); },
                                       [] (double lo, double hi, double v) { return std::log (v / lo) / std::log (hi / lo); },
                                       [] (double lo, double hi, double v) { return juce::jlimit (lo, hi, v); } });
    cutoffKnob.textFromValueFunction = [] (double hz)
    {
        return hz >= 1000.0 ? juce::String (hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " kHz"
                            : juce::String (juce::roundToInt (hz)) + " Hz";
    };
    setUpKnob (cutoffKnob, sampler::kDefaultCutoffHz, "Filter cutoff, 20 Hz to 20 kHz (double-click for 1 kHz)");
    cutoffKnob.onValueChange = [this] { filterChanged(); updateKnobCaptions(); };

    resonanceKnob.setRange (0.0, 1.0, 0.01);
    resonanceKnob.textFromValueFunction = [] (double r) { return juce::String (juce::roundToInt (r * 100.0)) + "%"; };
    setUpKnob (resonanceKnob, sampler::kDefaultResonance, "Filter resonance (double-click for none)");
    resonanceKnob.onValueChange = [this] { filterChanged(); updateKnobCaptions(); };

    // --- Amplitude envelope (ADSR) ---
    // Times on a skewed scale, so the short times drums need get most of the travel.
    auto timeText = [] (double ms)
    {
        return ms < 1000.0 ? juce::String (juce::roundToInt (ms)) + " ms" : juce::String (ms / 1000.0, 2) + " s";
    };
    for (auto* knob : { &attackKnob, &decayKnob, &releaseKnob })
    {
        knob->setRange (0.0, sampler::kMaxEnvelopeMs, 1.0);
        knob->setSkewFactorFromMidPoint (300.0);
        knob->textFromValueFunction = timeText;
        knob->onValueChange = [this] { envelopeChanged(); updateKnobCaptions(); };
    }
    setUpKnob (attackKnob, sampler::kDefaultAttackMs, "Attack: how long the sound takes to fade in, 0 to 5 s (double-click for 0)");
    setUpKnob (decayKnob, sampler::kDefaultDecayMs, "Decay: how long it takes to fall from full level to the Sustain level, 0 to 5 s (double-click for 0)");
    setUpKnob (releaseKnob, sampler::kDefaultReleaseMs,
               "Release: fade-out time, 0 to 5 s (double-click for 0). In Loop mode it starts on note-off; "
               "in one-shot mode it fades out the end of the sample, finishing at End.");

    sustainKnob.setRange (0.0, 1.0, 0.01);
    sustainKnob.textFromValueFunction = [] (double s) { return juce::String (juce::roundToInt (s * 100.0)) + "%"; };
    setUpKnob (sustainKnob, sampler::kDefaultSustain, "Sustain: the level held after Decay, 0 to 100% (double-click for 100%)");
    sustainKnob.onValueChange = [this] { envelopeChanged(); updateKnobCaptions(); };

    filterTypeBox.addItem ("Off", 1 + (int) sampler::FilterType::off);
    filterTypeBox.addItem ("Low-pass", 1 + (int) sampler::FilterType::lowPass);
    filterTypeBox.addItem ("High-pass", 1 + (int) sampler::FilterType::highPass);
    filterTypeBox.addItem ("Band-pass", 1 + (int) sampler::FilterType::bandPass);
    filterTypeBox.setTooltip ("Filter type for this track");
    filterTypeBox.onChange = [this] { filterChanged(); };
    addAndMakeVisible (filterTypeBox);

    // --- Stretch to BPM ---
    stretchToggle.setTooltip ("Time-stretch this sample, keeping its pitch, so its length in beats fits the project tempo. "
                              "In Loop mode the loop is what lasts that many beats.");
    stretchToggle.onClick = [this] { stretchChanged (stretchToggle.getToggleState()); };
    addAndMakeVisible (stretchToggle);

    for (int i = 0; i < (int) std::size (beatChoices); ++i)
        beatsBox.addItem (beatsText (beatChoices[i]), i + 1);
    beatsBox.setTooltip ("How many beats the sample (or its loop) lasts. It is stretched to last that long at the project tempo.");
    beatsBox.onChange = [this] { stretchChanged (false); };
    addAndMakeVisible (beatsBox);

    stretchInfo.setFont (juce::FontOptions (12.0f));
    stretchInfo.setJustificationType (juce::Justification::centredLeft);
    stretchInfo.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.6f));
    stretchInfo.setMinimumHorizontalScale (0.8f);
    addAndMakeVisible (stretchInfo);

    for (auto* label : { &semitoneLabel, &centsLabel, &filterLabel, &cutoffLabel, &resonanceLabel, &stretchLabel, &beatsLabel,
                          &attackLabel, &decayLabel, &sustainLabel, &releaseLabel })
    {
        label->setFont (juce::FontOptions (10.0f));
        label->setJustificationType (juce::Justification::centred);
        label->setBorderSize ({});
        label->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.6f));
        label->setInterceptsMouseClicks (false, false);
        addAndMakeVisible (*label);
    }

    sampleChanged();
}

void LoopEditor::refreshSoundControls()
{
    semitoneKnob.setValue (engine.getPitchSemitones (trackIndex), juce::dontSendNotification);
    centsKnob.setValue (engine.getPitchCents (trackIndex), juce::dontSendNotification);
    filterTypeBox.setSelectedId (1 + (int) engine.getFilterType (trackIndex), juce::dontSendNotification);
    cutoffKnob.setValue (engine.getFilterCutoff (trackIndex), juce::dontSendNotification);
    resonanceKnob.setValue (engine.getFilterResonance (trackIndex), juce::dontSendNotification);

    const auto envelope = engine.getEnvelope (trackIndex);
    attackKnob.setValue (envelope.attackMs, juce::dontSendNotification);
    decayKnob.setValue (envelope.decayMs, juce::dontSendNotification);
    sustainKnob.setValue (envelope.sustain, juce::dontSendNotification);
    releaseKnob.setValue (envelope.releaseMs, juce::dontSendNotification);

    const bool filterOn = engine.getFilterType (trackIndex) != sampler::FilterType::off;
    cutoffKnob.setEnabled (filterOn);
    resonanceKnob.setEnabled (filterOn);
    cutoffKnob.setAlpha (filterOn ? 1.0f : 0.4f);
    resonanceKnob.setAlpha (filterOn ? 1.0f : 0.4f);

    const bool stretchOn = engine.isStretchOn (trackIndex);
    stretchToggle.setToggleState (stretchOn, juce::dontSendNotification);
    stretchToggle.setEnabled (sample != nullptr);
    beatsBox.setSelectedId (beatsId (engine.getStretchBeats (trackIndex)), juce::dontSendNotification);
    beatsBox.setEnabled (stretchOn);
    beatsBox.setAlpha (stretchOn ? 1.0f : 0.4f);

    semitoneKnob.setTooltip (stretchOn ? "Pitch in semitones, -24 to +24 (double-click for 0). Stretch to BPM keeps the length."
                                       : "Pitch in semitones, -24 to +24 (double-click for 0). Higher pitch also plays shorter.");
    updateStretchInfo();
}

void LoopEditor::stretchChanged (bool guessBeats)
{
    double beats = beatChoices[juce::jlimit (0, (int) std::size (beatChoices) - 1, beatsBox.getSelectedId() - 1)];

    // Turning it on: start from a sensible length, from the sample's span.
    if (guessBeats && sample != nullptr)
        beats = sampler::guessStretchBeats (sampler::stretchSpanFrames (engine.getRegion (trackIndex)),
                                            sample->sampleRate, engine.getTempo());

    engine.setStretch (trackIndex, stretchToggle.getToggleState(), beats);
    refreshSoundControls();
}

void LoopEditor::updateStretchInfo()
{
    juce::String text;

    if (sample != nullptr && engine.isStretchOn (trackIndex))
    {
        const auto r = engine.getRegion (trackIndex);
        const double span = sampler::stretchSpanFrames (r);
        const double beats = engine.getStretchBeats (trackIndex);
        const double tempo = engine.getTempo();
        const double original = sampler::originalBpm (span, sample->sampleRate, beats);
        const double wanted = beats * 60.0 / tempo / (span / sample->sampleRate);
        const double factor = juce::jlimit (sampler::kMinStretchFactor, sampler::kMaxStretchFactor, wanted);

        text << (r.loop ? "Loop is " : "Sample is ") << juce::String (original, 1) << " BPM, played at "
             << juce::String (tempo, juce::approximatelyEqual (tempo, std::round (tempo)) ? 0 : 1) << " BPM ("
             << juce::String (juce::roundToInt (100.0 / factor)) << "% speed)";

        if (wanted > sampler::kMaxStretchFactor || wanted < sampler::kMinStretchFactor)
            text << ". Limited to " << (factor > 1.0 ? "4x slower" : "4x faster") << "; try another length";
        else if (! engine.isStretchReady (trackIndex))
            text << ". Stretching...";
    }

    if (text != stretchInfo.getText())
        stretchInfo.setText (text, juce::dontSendNotification);
}

void LoopEditor::updateKnobCaptions (const juce::Component* leaving)
{
    auto caption = [leaving] (juce::Slider& knob, juce::Label& label, const char* name)
    {
        const bool showValue = knob.isMouseButtonDown() || (&knob != leaving && knob.isMouseOver());
        label.setText (showValue ? knob.getTextFromValue (knob.getValue()) : juce::String (name),
                       juce::dontSendNotification);
    };
    caption (semitoneKnob, semitoneLabel, "Pitch");
    caption (centsKnob, centsLabel, "Fine");
    caption (cutoffKnob, cutoffLabel, "Cutoff");
    caption (resonanceKnob, resonanceLabel, "Res");
    caption (attackKnob, attackLabel, "Attack");
    caption (decayKnob, decayLabel, "Decay");
    caption (sustainKnob, sustainLabel, "Sustain");
    caption (releaseKnob, releaseLabel, "Release");
}

void LoopEditor::mouseEnter (const juce::MouseEvent&) { updateKnobCaptions(); }
void LoopEditor::mouseExit (const juce::MouseEvent& e) { updateKnobCaptions (e.eventComponent); }

void LoopEditor::pitchChanged()
{
    engine.setPitch (trackIndex, (float) semitoneKnob.getValue(), (float) centsKnob.getValue());
}

void LoopEditor::filterChanged()
{
    const auto type = sampler::toFilterType (filterTypeBox.getSelectedId() - 1);
    engine.setFilter (trackIndex, type, (float) cutoffKnob.getValue(), (float) resonanceKnob.getValue());
    refreshSoundControls();
}

void LoopEditor::envelopeChanged()
{
    engine.setEnvelope (trackIndex, { (float) attackKnob.getValue(), (float) decayKnob.getValue(),
                                      (float) sustainKnob.getValue(), (float) releaseKnob.getValue() });
}

void LoopEditor::setTrackIndex (int index)
{
    trackIndex = index;
    dragging = Marker::none;
    sampleChanged();
}

void LoopEditor::sampleChanged()
{
    sample = engine.getSample (trackIndex);
    loopToggle.setToggleState (engine.isLooping (trackIndex), juce::dontSendNotification);
    previewButton.setEnabled (sample != nullptr);
    loopToggle.setEnabled (sample != nullptr);
    fileLabel.setText (sample != nullptr ? sample->file.getFileName() + "  ·  "
                                               + juce::String (sample->getLengthSeconds(), 2) + " s  ·  "
                                               + juce::String (sample->sampleRate / 1000.0, 1) + " kHz  ·  "
                                               + (sample->buffer.getNumChannels() > 1 ? "stereo" : "mono")
                                         : juce::String(),
                       juce::dontSendNotification);
    refreshSoundControls();
    rebuildPeaks();
    updateLabels();
    repaint();
}

void LoopEditor::updatePlayPosition()
{
    updateStretchInfo(); // "Stretching..." clears when the new copy lands

    const auto pos = engine.getPlayPosition (trackIndex);
    if (! juce::approximatelyEqual (pos, playPosition))
    {
        playPosition = pos;
        repaint (waveformArea);
    }
}

juce::String LoopEditor::formatTime (double frames) const
{
    if (sample == nullptr)
        return {};
    return juce::String (frames / sample->sampleRate, 3) + " s";
}

void LoopEditor::updateLabels()
{
    if (sample == nullptr)
    {
        startLabel.setText ("Start", juce::dontSendNotification);
        endLabel.setText ("End", juce::dontSendNotification);
        return;
    }

    const auto r = engine.getRegion (trackIndex);
    auto startText = "Start " + formatTime (r.start);
    auto endText = "End " + formatTime (r.end);

    if (r.loop)
    {
        startText << "   Loop " << formatTime (r.loopStart);
        endText = "Loop end " + formatTime (r.loopEnd) + "   " + endText;
    }

    startLabel.setText (startText, juce::dontSendNotification);
    endLabel.setText (endText, juce::dontSendNotification);
}

void LoopEditor::rebuildPeaks()
{
    peaks.clear();
    const int width = waveformArea.getWidth();
    if (sample == nullptr || width <= 0)
        return;

    const auto& buf = sample->buffer;
    const auto length = (double) buf.getNumSamples();
    peaks.resize ((size_t) width);

    for (int x = 0; x < width; ++x)
    {
        const auto from = (int) (length * x / width);
        const auto to = juce::jmax (from + 1, (int) (length * (x + 1) / width));
        float lo = 0.0f, hi = 0.0f;

        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        {
            const auto range = juce::FloatVectorOperations::findMinAndMax (buf.getReadPointer (ch, from), to - from);
            lo = juce::jmin (lo, range.getStart());
            hi = juce::jmax (hi, range.getEnd());
        }

        peaks[(size_t) x] = { lo, hi };
    }
}

float LoopEditor::frameToX (double frame) const
{
    if (sample == nullptr || sample->getLength() == 0)
        return (float) waveformArea.getX();

    return (float) waveformArea.getX() + (float) (frame / (double) sample->getLength()) * (float) waveformArea.getWidth();
}

double LoopEditor::xToFrame (float x) const
{
    if (sample == nullptr || waveformArea.getWidth() <= 0)
        return 0.0;

    const auto proportion = juce::jlimit (0.0, 1.0, (double) (x - (float) waveformArea.getX()) / waveformArea.getWidth());
    return proportion * (double) sample->getLength();
}

LoopEditor::Marker LoopEditor::markerAt (juce::Point<float> p) const
{
    if (sample == nullptr || ! waveformArea.toFloat().expanded (grabDistance, 0).contains (p))
        return Marker::none;

    const auto r = engine.getRegion (trackIndex);
    Marker best = Marker::none;
    float bestDistance = grabDistance;

    auto consider = [&] (Marker m, double frame)
    {
        const auto d = std::abs (frameToX (frame) - p.x);
        if (d <= bestDistance)
        {
            best = m;
            bestDistance = d;
        }
    };

    // Loop markers sit in the top half, start/end in the bottom half, so
    // markers at the same spot can still be grabbed separately.
    const bool topHalf = p.y < (float) waveformArea.getCentreY();
    if (r.loop && topHalf)
    {
        consider (Marker::loopStart, r.loopStart);
        consider (Marker::loopEnd, r.loopEnd);
    }
    else
    {
        consider (Marker::start, r.start);
        consider (Marker::end, r.end);
    }

    return best;
}

void LoopEditor::mouseMove (const juce::MouseEvent& e)
{
    if (e.eventComponent != this)
        return; // a knob's event (we listen to them for their captions)

    setMouseCursor (markerAt (e.position) != Marker::none ? juce::MouseCursor::LeftRightResizeCursor
                                                          : juce::MouseCursor::NormalCursor);
}

void LoopEditor::mouseDown (const juce::MouseEvent& e)
{
    if (e.eventComponent != this)
        return;

    dragging = markerAt (e.position);
}

void LoopEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (e.eventComponent != this || dragging == Marker::none)
        return;

    auto r = engine.getRegion (trackIndex);
    const auto frame = xToFrame (e.position.x);

    switch (dragging)
    {
        case Marker::start:
            r.start = juce::jmin (frame, r.end - sampler::kMinRegionFrames);
            r.loopStart = juce::jmax (r.loopStart, r.start);
            break;
        case Marker::end:
            r.end = juce::jmax (frame, r.start + sampler::kMinRegionFrames);
            r.loopEnd = juce::jmin (r.loopEnd, r.end);
            break;
        case Marker::loopStart:
            r.loopStart = juce::jlimit (r.start, r.loopEnd - sampler::kMinRegionFrames, frame);
            break;
        case Marker::loopEnd:
            r.loopEnd = juce::jlimit (r.loopStart + sampler::kMinRegionFrames, r.end, frame);
            break;
        case Marker::none:
            break;
    }

    engine.setRegion (trackIndex, r);
    updateLabels();
    updateStretchInfo();
    repaint();
}

void LoopEditor::mouseUp (const juce::MouseEvent&)
{
    dragging = Marker::none;
    updateKnobCaptions();
}

void LoopEditor::resized()
{
    auto area = getLocalBounds().reduced (8);

    auto top = area.removeFromTop (22);
    previewButton.setBounds (top.removeFromRight (80));
    top.removeFromRight (8);
    loopToggle.setBounds (top.removeFromRight (70));
    fileLabel.setBounds (top);
    area.removeFromTop (4);

    // Sound controls: each knob sits above its caption, like the lanes.
    auto controls = area.removeFromTop (52);
    auto layoutKnob = [&controls] (juce::Slider& knob, juce::Label& label)
    {
        auto column = controls.removeFromLeft (50);
        label.setBounds (column.removeFromBottom (11));
        knob.setBounds (column.withSizeKeepingCentre (44, column.getHeight()));
    };
    layoutKnob (semitoneKnob, semitoneLabel);
    layoutKnob (centsKnob, centsLabel);
    controls.removeFromLeft (20);
    {
        auto column = controls.removeFromLeft (110);
        filterLabel.setBounds (column.removeFromBottom (11));
        filterTypeBox.setBounds (column.withSizeKeepingCentre (106, 24));
    }
    controls.removeFromLeft (6);
    layoutKnob (cutoffKnob, cutoffLabel);
    layoutKnob (resonanceKnob, resonanceLabel);
    controls.removeFromLeft (20);
    layoutKnob (attackKnob, attackLabel);
    layoutKnob (decayKnob, decayLabel);
    layoutKnob (sustainKnob, sustainLabel);
    layoutKnob (releaseKnob, releaseLabel);
    controls.removeFromLeft (20);
    {
        auto column = controls.removeFromLeft (130);
        stretchLabel.setBounds (column.removeFromBottom (11));
        stretchToggle.setBounds (column.withSizeKeepingCentre (130, 24));
    }
    controls.removeFromLeft (6);
    {
        auto column = controls.removeFromLeft (140);
        beatsLabel.setBounds (column.removeFromBottom (11));
        beatsBox.setBounds (column.withSizeKeepingCentre (136, 24));
    }
    controls.removeFromLeft (10);
    stretchInfo.setBounds (controls.withTrimmedBottom (11));
    area.removeFromTop (4);

    auto bottom = area.removeFromBottom (22);
    startLabel.setBounds (bottom.removeFromLeft (bottom.getWidth() / 2));
    endLabel.setBounds (bottom);
    area.removeFromBottom (4);

    waveformArea = area;
    rebuildPeaks();
}

void LoopEditor::paint (juce::Graphics& g)
{
    const auto bg = findColour (juce::ResizableWindow::backgroundColourId);
    g.setColour (bg.brighter (0.06f));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);

    const auto wave = waveformArea.toFloat();
    g.setColour (bg.darker (0.35f));
    g.fillRect (wave);

    g.setColour (juce::Colours::white.withAlpha (0.12f));
    g.drawHorizontalLine ((int) wave.getCentreY(), wave.getX(), wave.getRight());

    if (sample == nullptr)
    {
        g.setColour (juce::Colours::white.withAlpha (0.5f));
        g.setFont (juce::FontOptions (15.0f));
        g.drawText (trackName + ": no sample loaded. Click Load, or drop a WAV or AIFF file here.",
                    waveformArea, juce::Justification::centred);
        return;
    }

    const auto r = engine.getRegion (trackIndex);
    const float xStart = frameToX (r.start), xEnd = frameToX (r.end);

    // Dim what will not play.
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (wave.getX(), wave.getY(), xStart, wave.getBottom()));
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (xEnd, wave.getY(), wave.getRight(), wave.getBottom()));

    if (r.loop)
    {
        g.setColour (loopColour.withAlpha (0.14f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (frameToX (r.loopStart), wave.getY(),
                                                               frameToX (r.loopEnd), wave.getBottom()));
    }

    // Waveform
    const float mid = wave.getCentreY(), halfHeight = wave.getHeight() * 0.48f;
    for (size_t i = 0; i < peaks.size(); ++i)
    {
        const float x = wave.getX() + (float) i;
        const bool inRegion = x >= xStart && x <= xEnd;
        g.setColour (waveColour.withAlpha (inRegion ? 0.9f : 0.35f));
        g.drawVerticalLine ((int) x, mid - peaks[i].second * halfHeight, mid - peaks[i].first * halfHeight + 1.0f);
    }

    // Markers with small grab handles.
    auto drawMarker = [&] (double frame, juce::Colour colour, bool handleOnTop)
    {
        const float x = frameToX (frame);
        g.setColour (colour);
        g.fillRect (x - 1.0f, wave.getY(), 2.0f, wave.getHeight());
        const float hy = handleOnTop ? wave.getY() : wave.getBottom() - 10.0f;
        g.fillRect (x - 5.0f, hy, 10.0f, 10.0f);
    };

    drawMarker (r.start, startEndColour, false);
    drawMarker (r.end, startEndColour, false);
    if (r.loop)
    {
        drawMarker (r.loopStart, loopColour, true);
        drawMarker (r.loopEnd, loopColour, true);
    }

    if (playPosition >= 0.0)
    {
        g.setColour (juce::Colours::white);
        g.fillRect (frameToX (playPosition) - 0.5f, wave.getY(), 1.5f, wave.getHeight());
    }
}
