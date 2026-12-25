#include "MainComponent.h"

#include "ui/SettingsComponent.h"

MainComponent::MainComponent()
{
    session.setMidiMap (settings.getMidiMap());

    view.onSettings = [this] { openSettings(); };
    view.onProjectChanged = [this] (const juce::File& folder) { settings.setLastProject (folder); };
    view.getTransport().onRecordChanged = [this] (bool shouldRecord)
    {
        if (shouldRecord)
            startRecording();
        else
            stopRecording();
    };
    addAndMakeVisible (view);

    // Audio and MIDI devices. Restore the last setup if there is one.
    const auto savedState = settings.getAudioDeviceState();
    const auto error = deviceManager.initialise (2, 2, savedState.get(), true);
    if (error.isNotEmpty())
    {
        DBG ("Audio device error: " << error);
    }

    if (savedState == nullptr)
        for (const auto& input : juce::MidiInput::getAvailableDevices())
            deviceManager.setMidiInputDeviceEnabled (input.identifier, true);

    deviceManager.addAudioCallback (this);
    deviceManager.addMidiInputDeviceCallback ({}, this); // all enabled MIDI inputs
    deviceManager.addChangeListener (this);

    setWantsKeyboardFocus (true);
    setSize (SamplerView::defaultWidth, SamplerView::defaultHeight);
    startTimerHz (30);

    // Reopen the project from last time, if it still exists.
    if (const auto last = settings.getLastProject(); last.isDirectory())
        view.applyProject (last);
}

MainComponent::~MainComponent()
{
    stopTimer();
    recorder.stop();
    deviceManager.removeChangeListener (this);
    deviceManager.removeMidiInputDeviceCallback ({}, this);
    deviceManager.removeAudioCallback (this);

    if (settingsWindow != nullptr)
        delete settingsWindow.getComponent();
}

// ---------------------------------------------------------------------------
// Audio thread

void MainComponent::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    sampleRate.store (device->getCurrentSampleRate());
    session.engine.prepare (device->getCurrentSampleRate());
}

void MainComponent::audioDeviceStopped() {}

void MainComponent::audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputChannels,
                                                      float* const* outputChannelData, int numOutputChannels,
                                                      int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    float peak = 0.0f;
    for (int ch = 0; ch < numInputChannels; ++ch)
        if (inputChannelData[ch] != nullptr)
            peak = juce::jmax (peak, juce::FloatVectorOperations::findMaximum (inputChannelData[ch], numSamples),
                               -juce::FloatVectorOperations::findMinimum (inputChannelData[ch], numSamples));

    recorder.process (inputChannelData, numInputChannels, numSamples);

    // Keep the highest peak until the UI reads it.
    auto previous = inputPeak.load();
    while (peak > previous && ! inputPeak.compare_exchange_weak (previous, peak)) {}

    for (int ch = 0; ch < numOutputChannels; ++ch)
        if (outputChannelData[ch] != nullptr)
            juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);

    // Steps that start in this block, then render with them at exact frames.
    std::array<sampler::StepEvent, 128> events;
    const int numEvents = session.sequencer.advance (sampleRate.load(), numSamples, events.data(), (int) events.size());
    session.engine.render (outputChannelData, numOutputChannels, numSamples, events.data(), numEvents);
}

void MainComponent::startRecording()
{
    auto* device = deviceManager.getCurrentAudioDevice();
    const int inputs = device != nullptr ? device->getActiveInputChannels().countNumberOfSetBits() : 0;
    const double rate = device != nullptr ? device->getCurrentSampleRate() : 0.0;

    recordingTrack = view.getSelectedTrack();
    const auto error = recorder.start (Recorder::makeRecordingFile (settings.getRecordingsFolder(), recordingTrack), rate,
                                       juce::jmin (2, inputs), settings.getRecordBitDepth());
    if (error.isNotEmpty())
    {
        view.getTransport().setRecording (false);
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not start recording",
                                                error, {}, this);
        return;
    }

    view.getTransport().setRecording (true, 0.0);
}

void MainComponent::stopRecording()
{
    const bool dropped = recorder.hasDroppedSamples();
    const auto file = recorder.stop();
    view.getTransport().setRecording (false);

    if (file.existsAsFile())
        view.loadIntoTrack (recordingTrack, file);

    if (dropped)
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Recording has gaps",
                                                "The disk could not keep up, so parts of the recording were lost.",
                                                {}, this);
}

// ---------------------------------------------------------------------------
// MIDI thread

void MainComponent::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    if (! message.isNoteOnOrOff())
        return;

    const int track = session.getMidiMap().trackForNote (message.getNoteNumber(), message.getChannel());
    if (track < 0)
        return;

    if (message.isNoteOn())
    {
        session.engine.trigger (track, message.getFloatVelocity());
        session.noteHit (track);
    }
    else
    {
        session.engine.release (track);
    }
}

// ---------------------------------------------------------------------------
// Message thread

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // The device setup changed (from Settings, or a device was unplugged).
    const auto state = deviceManager.createStateXml();
    settings.setAudioDeviceState (state.get());
}

void MainComponent::timerCallback()
{
    view.getTransport().setInputLevel (inputPeak.exchange (0.0f));

    if (recorder.isRecording())
    {
        const auto seconds = recorder.getSecondsRecorded();
        view.getTransport().setRecording (true, seconds);

        // Stop before a take becomes longer than a track can load.
        if (seconds * sampleRate.load() >= (double) SamplerEngine::maxFileFrames)
            stopRecording();
    }
}

void MainComponent::openSettings()
{
    if (settingsWindow != nullptr)
    {
        settingsWindow->toFront (true);
        return;
    }

    auto content = std::make_unique<SettingsComponent> (deviceManager, settings);
    content->onMidiMapChanged = [this] (const sampler::MidiMap& map) { session.setMidiMap (map); };
    content->setSize (SettingsComponent::preferredWidth, SettingsComponent::preferredHeight);

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (content.release());
    options.dialogTitle = "Settings";
    options.dialogBackgroundColour = getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = true;
    options.componentToCentreAround = this;

    settingsWindow = options.launchAsync();
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    return view.handleShortcut (key);
}

void MainComponent::resized()
{
    view.setBounds (getLocalBounds());
}
