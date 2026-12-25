#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <functional>

// One control of one track, as the host sees it for automation.
//
// The value itself lives in the SamplerSession, where the window also edits
// it; this reads and writes it there, so the two can never disagree. set runs
// on the audio thread, so it must be real-time safe.
class TrackParameter final : public juce::RangedAudioParameter
{
public:
    struct Access
    {
        std::function<float()> get;
        std::function<void (float)> set;
        std::function<juce::String (float)> toText;
        std::function<float (const juce::String&)> fromText;
    };

    TrackParameter (const juce::ParameterID& parameterId, const juce::String& parameterName,
                    juce::NormalisableRange<float> valueRange, float defaultValue, bool isSwitch, Access valueAccess)
        : RangedAudioParameter (parameterId, parameterName),
          range (std::move (valueRange)), initial (defaultValue), onOff (isSwitch), access (std::move (valueAccess))
    {
        markAsKnown();
    }

    const juce::NormalisableRange<float>& getNormalisableRange() const override { return range; }
    float getValue() const override { return convertTo0to1 (access.get()); }
    float getDefaultValue() const override { return convertTo0to1 (initial); }
    bool isBoolean() const override { return onOff; }
    bool isDiscrete() const override { return onOff; }
    int getNumSteps() const override { return onOff ? 2 : AudioProcessorParameter::getNumSteps(); }

    void setValue (float newValue) override
    {
        access.set (convertFrom0to1 (newValue));
        markAsKnown();
    }

    juce::String getText (float value, int maxLength) const override
    {
        const auto text = access.toText (convertFrom0to1 (value));
        return maxLength > 0 ? text.substring (0, maxLength) : text;
    }

    float getValueForText (const juce::String& text) const override { return convertTo0to1 (access.fromText (text)); }

    // --- Telling the host about edits made in the window (message thread) ---

    // The host knows the current value; called after it set or restored it.
    void markAsKnown() { known = getValue(); }

    // Tells the host if the value changed since. The change counts as one
    // gesture for as long as the mouse is held, so the host's own automation
    // does not fight a knob that is being turned.
    void tellHost (bool mouseIsDown)
    {
        const float value = getValue();
        const bool changed = std::abs (value - known.load()) > 1.0e-6f;

        if (changed)
        {
            if (! inGesture)
                beginChangeGesture();
            inGesture = true;
            known = value;
            sendValueChangedMessageToListeners (value);
        }

        if (inGesture && ! mouseIsDown)
        {
            inGesture = false;
            endChangeGesture();
        }
    }

private:
    const juce::NormalisableRange<float> range;
    const float initial;
    const bool onOff;
    const Access access;
    std::atomic<float> known { 0.0f };
    bool inGesture = false;
};
