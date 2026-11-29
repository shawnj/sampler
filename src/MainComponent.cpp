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
        playPosition.store (0);
        playing.store (shouldPlay);
    };
    transport.onRecordChanged = [this] (bool)
    {
        // Recording arrives in v0.4.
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

    addAndMakeVisible (loopEditor);

    // Drum-player lanes
    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        lanes[(size_t) i] = std::make_unique<LaneRow> (i);
        lanes[(size_t) i]->onSelect = [this] (int index) { selectTrack (index); };
        addAndMakeVisible (*lanes[(size_t) i]);
    }

    selectTrack (0);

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

    // Keep the highest peak until the UI reads it.
    auto previous = inputPeak.load();
    while (peak > previous && ! inputPeak.compare_exchange_weak (previous, peak)) {}

    for (int ch = 0; ch < numOutputChannels; ++ch)
        if (outputChannelData[ch] != nullptr)
            juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);

    if (playing.load())
        playPosition.fetch_add (numSamples);
}

// ---------------------------------------------------------------------------
// MIDI thread

void MainComponent::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    if (! message.isNoteOn())
        return;

    sampler::MidiMap map;
    map.channel = midiChannel.load();
    for (int i = 0; i < sampler::kNumTracks; ++i)
        map.notes[(size_t) i] = midiNotes[(size_t) i].load();

    const int track = map.trackForNote (message.getNoteNumber(), message.getChannel());
    if (track >= 0)
        midiHits.fetch_or (1u << (unsigned) track);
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

    const auto hits = midiHits.exchange (0);
    for (int i = 0; i < sampler::kNumTracks; ++i)
        if ((hits & (1u << (unsigned) i)) != 0)
            lanes[(size_t) i]->flash();

    // Each lane counts its own steps against the shared sample clock.
    const bool isPlaying = playing.load();
    const auto position = playPosition.load();
    const auto rate = sampleRate.load();
    const auto bpm = transport.getBpm();

    for (auto& lane : lanes)
    {
        if (! isPlaying)
        {
            lane->setPlayheadStep (-1);
            continue;
        }

        const auto stepLength = sampler::stepLengthSamples (bpm, lane->getNoteValue(), rate);
        const auto step = (int64_t) ((double) position / stepLength);
        lane->setPlayheadStep ((int) (step % lane->getNumSteps()));
    }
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
                              [] (const juce::FileChooser&)
                              {
                                  // Sample loading arrives in v0.2.
                              });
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
