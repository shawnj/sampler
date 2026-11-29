#include "MainComponent.h"

#include "Timing.h"
#include "ui/SettingsComponent.h"

MainComponent::MainComponent()
{
    updateMidiMap (settings.getMidiMap());

    // Transport
    transport.onSettings = [this] { openSettings(); };
    transport.onLoad = [this] { loadSample(); };
    transport.onPlayStateChanged = [this] (bool shouldPlay)
    {
        sequencer.setPlaying (shouldPlay);
        if (! shouldPlay)
            engine.stopAll();
    };
    transport.onBpmChanged = [this] (double bpm) { sequencer.setBpm (bpm); };
    sequencer.setBpm (transport.getBpm());
    transport.onRecordChanged = [this] (bool shouldRecord)
    {
        if (shouldRecord)
            startRecording();
        else
            stopRecording();
    };
    addAndMakeVisible (transport);

    // Track tabs
    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto& tab = trackTabs[(size_t) i];
        tab.setButtonText ("Track " + juce::String (i + 1));
        tab.setClickingTogglesState (true);
        tab.setRadioGroupId (1001);
        tab.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff4da3ff));
        tab.onClick = [this, i] { selectTrack (i); };
        addAndMakeVisible (tab);
    }

    loopEditor.onPreview = [this] { previewTrack(); };
    addAndMakeVisible (loopEditor);

    // Drum-player lanes
    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        lanes[(size_t) i] = std::make_unique<LaneRow> (i);
        lanes[(size_t) i]->onSelect = [this] (int index) { selectTrack (index); };
        lanes[(size_t) i]->onPatternChanged = [this] (int index) { pushPattern (index); };
        lanes[(size_t) i]->onMuteChanged = [this] (int index, bool muted) { sequencer.setMuted (index, muted); };
        addAndMakeVisible (*lanes[(size_t) i]);
    }

    selectTrack (0);

    for (int i = 0; i < sampler::kNumTracks; ++i)
        pushPattern (i);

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

    setSize (1100, 720);
    startTimerHz (30);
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
    engine.prepare (device->getCurrentSampleRate());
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
    const int numEvents = sequencer.advance (sampleRate.load(), numSamples, events.data(), (int) events.size());
    engine.render (outputChannelData, numOutputChannels, numSamples, events.data(), numEvents);
}

void MainComponent::startRecording()
{
    auto* device = deviceManager.getCurrentAudioDevice();
    const int inputs = device != nullptr ? device->getActiveInputChannels().countNumberOfSetBits() : 0;
    const double rate = device != nullptr ? device->getCurrentSampleRate() : 0.0;

    recordingTrack = selectedTrack;
    const auto error = recorder.start (Recorder::makeRecordingFile (recordingTrack), rate,
                                       juce::jmin (2, inputs), settings.getRecordBitDepth());
    if (error.isNotEmpty())
    {
        transport.setRecording (false);
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not start recording",
                                                error, {}, this);
        return;
    }

    transport.setRecording (true, 0.0);
}

void MainComponent::stopRecording()
{
    const bool dropped = recorder.hasDroppedSamples();
    const auto file = recorder.stop();
    transport.setRecording (false);

    if (file.existsAsFile())
        loadIntoTrack (recordingTrack, file);

    if (dropped)
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Recording has gaps",
                                                "The disk could not keep up, so parts of the recording were lost.",
                                                {}, this);
}

void MainComponent::pushPattern (int track)
{
    const auto& lane = *lanes[(size_t) track];
    sequencer.setPattern (track, lane.getStepMask(), lane.getNumSteps(), lane.getNoteValue());
}

// ---------------------------------------------------------------------------
// MIDI thread

void MainComponent::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    if (! message.isNoteOnOrOff())
        return;

    sampler::MidiMap map;
    map.channel = midiChannel.load();
    for (int i = 0; i < sampler::kNumTracks; ++i)
        map.notes[(size_t) i] = midiNotes[(size_t) i].load();

    const int track = map.trackForNote (message.getNoteNumber(), message.getChannel());
    if (track < 0)
        return;

    if (message.isNoteOn())
    {
        engine.trigger (track, message.getFloatVelocity());
        midiHits.fetch_or (1u << (unsigned) track);
    }
    else
    {
        engine.release (track);
    }
}

void MainComponent::updateMidiMap (const sampler::MidiMap& map)
{
    midiChannel.store (map.channel);
    for (int i = 0; i < sampler::kNumTracks; ++i)
        midiNotes[(size_t) i].store (map.notes[(size_t) i]);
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
    transport.setInputLevel (inputPeak.exchange (0.0f));
    loopEditor.updatePlayPosition();

    if (recorder.isRecording())
    {
        const auto seconds = recorder.getSecondsRecorded();
        transport.setRecording (true, seconds);

        // Stop before a take becomes longer than a track can load.
        if (seconds * sampleRate.load() >= (double) SamplerEngine::maxFileFrames)
            stopRecording();
    }

    const auto hits = midiHits.exchange (0);
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if ((hits & (1u << (unsigned) i)) != 0)
            lanes[(size_t) i]->flash();

    // Each lane counts its own steps against the shared beat clock.
    const bool isPlaying = sequencer.isPlaying();
    const auto beats = sequencer.getBeatPosition();

    for (int i = 0; i < sampler::kNumTracks; ++i)
        lanes[(size_t) i]->setPlayheadStep (isPlaying ? sequencer.stepAt (i, beats) : -1);
}

void MainComponent::selectTrack (int index)
{
    selectedTrack = index;
    trackTabs[(size_t) index].setToggleState (true, juce::dontSendNotification);
    loopEditor.setTrackIndex (index);

    for (int i = 0; i < sampler::kNumTracks; ++i)
        lanes[(size_t) i]->setSelected (i == index);
}

void MainComponent::openSettings()
{
    if (settingsWindow != nullptr)
    {
        settingsWindow->toFront (true);
        return;
    }

    auto content = std::make_unique<SettingsComponent> (deviceManager, settings);
    content->onMidiMapChanged = [this] (const sampler::MidiMap& map) { updateMidiMap (map); };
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

void MainComponent::loadSample()
{
    fileChooser = std::make_unique<juce::FileChooser> ("Load a sample into Track " + juce::String (selectedTrack + 1),
                                                       juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                       "*.wav;*.aif;*.aiff");

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this, track = selectedTrack] (const juce::FileChooser& chooser)
                              {
                                  const auto file = chooser.getResult();
                                  if (file.existsAsFile())
                                      loadIntoTrack (track, file);
                              });
}

void MainComponent::loadIntoTrack (int track, const juce::File& file)
{
    const auto error = engine.loadFile (track, file);
    if (error.isNotEmpty())
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not load sample", error,
                                                {}, this);
        return;
    }

    lanes[(size_t) track]->setSampleName (file.getFileNameWithoutExtension());
    selectTrack (track);
    loopEditor.sampleChanged();
}

void MainComponent::loadFilesIntoTracks (const juce::StringArray& files)
{
    int track = 0;
    for (const auto& f : files)
    {
        const juce::File file (juce::File::getCurrentWorkingDirectory().getChildFile (f.unquoted()));
        if (track < sampler::kNumTracks && file.existsAsFile() && file.hasFileExtension ("wav;aif;aiff"))
            loadIntoTrack (track++, file);
    }

    if (track > 0)
        selectTrack (0);
}

void MainComponent::previewTrack()
{
    const int track = selectedTrack;

    // Preview starts the track; pressing it again stops a playing loop.
    if (engine.isLooping (track) && engine.getPlayPosition (track) >= 0.0)
        engine.release (track);
    else
        engine.trigger (track, 1.0f);
}

bool MainComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;aif;aiff"))
            return true;
    return false;
}

void MainComponent::filesDropped (const juce::StringArray& files, int x, int y)
{
    // Dropped on a lane: load into that track. Anywhere else: the selected track.
    int track = selectedTrack;
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if (lanes[(size_t) i]->getBounds().contains (x, y))
            track = i;

    for (const auto& f : files)
    {
        const juce::File file (f);
        if (file.hasFileExtension ("wav;aif;aiff"))
        {
            loadIntoTrack (track, file);
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// Layout

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
}

void MainComponent::resized()
{
    auto area = getLocalBounds().reduced (12);

    transport.setBounds (area.removeFromTop (48));
    area.removeFromTop (12);

    auto tabs = area.removeFromTop (32);
    for (auto& tab : trackTabs)
    {
        tab.setBounds (tabs.removeFromLeft (120));
        tabs.removeFromLeft (8);
    }
    area.removeFromTop (6);

    // Lanes take a fixed height at the bottom; the loop editor gets the rest.
    constexpr int laneHeight = 48, laneGap = 8;
    auto lanesArea = area.removeFromBottom (sampler::kNumTracks * (laneHeight + laneGap));
    area.removeFromBottom (6);
    loopEditor.setBounds (area);

    for (auto& lane : lanes)
    {
        lanesArea.removeFromTop (laneGap);
        lane->setBounds (lanesArea.removeFromTop (laneHeight));
    }
}
