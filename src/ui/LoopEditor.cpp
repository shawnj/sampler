#include "LoopEditor.h"

namespace
{
const juce::Colour waveColour { 0xff5ac8fa };
const juce::Colour startEndColour { 0xff4da3ff };
const juce::Colour loopColour { 0xffffa64d };
constexpr float grabDistance = 8.0f;
} // namespace

LoopEditor::LoopEditor (SamplerEngine& e) : engine (e)
{
    loopToggle.setTooltip ("Off: one-shot (plays Start to End once). On: plays Start to Loop End, then repeats the loop.");
    loopToggle.onClick = [this]
    {
        engine.setLooping (trackIndex, loopToggle.getToggleState());
        updateLabels();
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

    sampleChanged();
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
    rebuildPeaks();
    updateLabels();
    repaint();
}

void LoopEditor::updatePlayPosition()
{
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
    setMouseCursor (markerAt (e.position) != Marker::none ? juce::MouseCursor::LeftRightResizeCursor
                                                          : juce::MouseCursor::NormalCursor);
}

void LoopEditor::mouseDown (const juce::MouseEvent& e)
{
    dragging = markerAt (e.position);
}

void LoopEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging == Marker::none)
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
    repaint();
}

void LoopEditor::mouseUp (const juce::MouseEvent&)
{
    dragging = Marker::none;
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
        g.drawText ("Track " + juce::String (trackIndex + 1)
                        + ": no sample loaded. Click Load, or drop a WAV or AIFF file here.",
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
