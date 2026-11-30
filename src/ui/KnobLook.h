#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// Rotary knob drawing shared by the lane and track-editor knobs. JUCE's default
// rotary leaves a 10 px margin all round, which makes small knobs tiny; this
// one fills its bounds (less a hair for the stroke) and uses a slightly
// thicker arc so the knobs are easier to see and grab.
class KnobLook final : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                           float startAngle, float endAngle, juce::Slider& slider) override
    {
        const auto fill = slider.findColour (juce::Slider::rotarySliderFillColourId);
        const auto track = slider.findColour (juce::Slider::rotarySliderOutlineColourId);

        const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat().reduced (2.0f);
        const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) / 2.0f;
        const float angle = startAngle + sliderPos * (endAngle - startAngle);
        const float lineW = juce::jmax (2.5f, radius * 0.2f);
        const float arcRadius = radius - lineW * 0.5f;
        const auto centre = bounds.getCentre();

        juce::Path background;
        background.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
        g.setColour (track);
        g.strokePath (background, juce::PathStrokeType (lineW, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        if (slider.isEnabled())
        {
            juce::Path value;
            // Knobs centred on zero (pitch, fine, pan) fill from the middle.
            float fromAngle = startAngle;
            if (slider.getMaximum() > 0.0 && std::abs (slider.getMinimum() + slider.getMaximum()) < 1.0e-9)
                fromAngle = startAngle + (float) slider.valueToProportionOfLength (0.0) * (endAngle - startAngle);
            value.addCentredArc (centre.x, centre.y, arcRadius, arcRadius, 0.0f,
                                 juce::jmin (fromAngle, angle), juce::jmax (fromAngle, angle), true);
            g.setColour (fill);
            g.strokePath (value, juce::PathStrokeType (lineW, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        // Pointer from near the centre to the arc.
        const float inner = arcRadius * 0.25f, outer = arcRadius - lineW;
        const juce::Point<float> from (centre.x + inner * std::sin (angle), centre.y - inner * std::cos (angle));
        const juce::Point<float> to (centre.x + outer * std::sin (angle), centre.y - outer * std::cos (angle));
        g.setColour (slider.findColour (juce::Slider::thumbColourId));
        g.drawLine ({ from, to }, juce::jmax (2.0f, lineW * 0.7f));
    }

};
