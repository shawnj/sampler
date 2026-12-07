#include "MainComponent.h"

#include "Timing.h"
#include "ui/ExportComponent.h"
#include "ui/SettingsComponent.h"

namespace
{
juce::File projectsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Sampler").getChildFile ("Projects");
}
} // namespace

MainComponent::MainComponent()
{
    updateMidiMap (settings.getMidiMap());

    // Transport
    transport.onSettings = [this] { openSettings(); };
    transport.onLoad = [this] { loadSample(); };
    transport.onExport = [this] { openExport(); };
    transport.onProject = [this] (juce::Component& button) { showProjectMenu (button); };
    transport.onPlayStateChanged = [this] (bool shouldPlay)
    {
        sequencer.setPlaying (shouldPlay);
        if (! shouldPlay)
            engine.stopAll();
    };
    transport.onBpmChanged = [this] (double bpm)
    {
        sequencer.setBpm (bpm);
        engine.setTempo (bpm);
        loopEditor.tempoChanged();
    };
    sequencer.setBpm (transport.getBpm());
    engine.setTempo (transport.getBpm());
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
        lanes[(size_t) i]->onMuteChanged = [this] (int, bool) { updateMuteSolo(); };
        lanes[(size_t) i]->onSoloChanged = [this] (int, bool) { updateMuteSolo(); };
        lanes[(size_t) i]->onMixChanged = [this] (int index, float volumeDb, float pan)
        {
            engine.setVolumeDb (index, volumeDb);
            engine.setPan (index, pan);
        };
        lanes[(size_t) i]->onNameChanged = [this] (int index, const juce::String& name) { trackNameChanged (index, name); };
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

    setWantsKeyboardFocus (true);
    setSize (1100, 860);
    startTimerHz (30);

    // Reopen the project from last time, if it still exists.
    if (const auto last = settings.getLastProject(); last.isDirectory())
        if (applyProject (last).isNotEmpty())
            resetTracks();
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
    if (exportWindow != nullptr)
        delete exportWindow.getComponent();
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
    const auto error = recorder.start (Recorder::makeRecordingFile (settings.getRecordingsFolder(), recordingTrack), rate,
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
    loopEditor.setTrackName (project::displayTrackName (index, lanes[(size_t) index]->getTrackName()));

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
    fileChooser = std::make_unique<juce::FileChooser> ("Load a sample into " + project::displayTrackName (selectedTrack, lanes[(size_t) selectedTrack]->getTrackName()),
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

void MainComponent::trackNameChanged (int track, const juce::String& name)
{
    const auto display = project::displayTrackName (track, name);
    trackTabs[(size_t) track].setButtonText (display);
    trackTabs[(size_t) track].setTooltip (display + " (double-click its name in the lane to rename)");
    if (track == selectedTrack)
        loopEditor.setTrackName (display);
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

    trackFiles[(size_t) track] = file;
    lanes[(size_t) track]->setSampleName (file.getFileNameWithoutExtension());
    selectTrack (track);
    loopEditor.sampleChanged();
}

// ---------------------------------------------------------------------------
// Projects

bool MainComponent::hasContent() const
{
    for (const auto& f : trackFiles)
        if (f != juce::File())
            return true;
    return false;
}

void MainComponent::showProjectMenu (juce::Component& button)
{
    juce::PopupMenu menu;
    menu.addItem ("New Project", [this] { newProject(); });
    menu.addItem ("Open Project...", [this] { openProject(); });
    menu.addSeparator();
    menu.addItem ("Save Project", [this] { saveProject (false); });
    menu.addItem ("Save Project As...", [this] { saveProject (true); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&button));
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    const auto cmd = juce::ModifierKeys::commandModifier;

    if (key == juce::KeyPress ('s', cmd | juce::ModifierKeys::shiftModifier, 0)) { saveProject (true); return true; }
    if (key == juce::KeyPress ('s', cmd, 0)) { saveProject (false); return true; }
    if (key == juce::KeyPress ('o', cmd, 0)) { openProject(); return true; }
    if (key == juce::KeyPress ('n', cmd, 0)) { newProject(); return true; }
    if (key == juce::KeyPress::spaceKey)
    {
        transport.togglePlay();
        return true;
    }
    return false;
}

void MainComponent::parentHierarchyChanged()
{
    updateWindowTitle();
}

void MainComponent::updateWindowTitle()
{
    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
        window->setName (projectFolder == juce::File()
                             ? juce::String ("Sampler")
                             : projectFolder.getFileNameWithoutExtension() + " - Sampler");
}

// Works out which lanes the sequencer plays from every lane's mute and solo.
void MainComponent::updateMuteSolo()
{
    bool anySoloed = false;
    for (const auto& lane : lanes)
        anySoloed = anySoloed || (lane != nullptr && lane->isSoloed());

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto* lane = lanes[(size_t) i].get();
        if (lane == nullptr)
            continue;
        const bool silenced = ! sampler::isTrackAudible (lane->isMuted(), lane->isSoloed(), anySoloed);
        sequencer.setMuted (i, silenced);
        engine.setSilenced (i, silenced); // cut what is ringing right away
        lane->setSilencedBySolo (anySoloed && ! lane->isSoloed());
    }
}

void MainComponent::resetTracks()
{
    transport.setPlaying (false);
    sequencer.setPlaying (false);
    engine.stopAll();

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        engine.clearTrack (i);
        engine.setPitch (i, 0.0f, 0.0f);
        engine.setFilter (i, sampler::FilterType::off, sampler::kDefaultCutoffHz, sampler::kDefaultResonance);
        engine.setEnvelope (i, {});
        trackFiles[(size_t) i] = juce::File();
        lanes[(size_t) i]->setSampleName ({});
        lanes[(size_t) i]->setState (sampler::NoteValue::sixteenth, 16, 0, false);
        lanes[(size_t) i]->setTrackName ({});
        trackNameChanged (i, {});
    }

    transport.setBpm (120.0);
    sequencer.setBpm (120.0);
    engine.setTempo (120.0);
    projectFolder = juce::File();
    selectTrack (0);
    loopEditor.sampleChanged();
    updateWindowTitle();
}

void MainComponent::newProject()
{
    if (! hasContent())
    {
        resetTracks();
        settings.setLastProject ({});
        return;
    }

    const auto options = juce::MessageBoxOptions()
                             .withIconType (juce::MessageBoxIconType::QuestionIcon)
                             .withTitle ("New project")
                             .withMessage ("Clear all tracks and patterns? Anything not saved will be lost.")
                             .withButton ("Clear", 1)
                             .withButton ("Cancel", 0)
                             .withAssociatedComponent (this);

    juce::AlertWindow::showAsync (options, [safe = juce::Component::SafePointer<MainComponent> (this)] (int result)
    {
        if (result == 1 && safe != nullptr)
        {
            safe->resetTracks();
            safe->settings.setLastProject ({});
        }
    });
}

ProjectState MainComponent::captureProject() const
{
    ProjectState state;
    state.bpm = transport.getBpm();

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto& t = state.tracks[(size_t) i];
        const auto& lane = *lanes[(size_t) i];

        if (engine.getSample (i) != nullptr)
        {
            t.sample = trackFiles[(size_t) i];
            t.region = engine.getRegion (i);
        }

        t.noteValue = lane.getNoteValue();
        t.numSteps = lane.getNumSteps();
        t.stepMask = lane.getStepMask();
        t.muted = lane.isMuted();
        t.soloed = lane.isSoloed();
        t.volumeDb = lane.getVolumeDb();
        t.pan = lane.getPan();
        t.pitchSemitones = engine.getPitchSemitones (i);
        t.pitchCents = engine.getPitchCents (i);
        t.filterType = engine.getFilterType (i);
        t.filterCutoff = engine.getFilterCutoff (i);
        t.filterResonance = engine.getFilterResonance (i);
        t.stretchOn = engine.isStretchOn (i);
        t.stretchBeats = engine.getStretchBeats (i);
        t.envelope = engine.getEnvelope (i);
        t.name = lane.getTrackName();
    }

    return state;
}

juce::String MainComponent::applyProject (const juce::File& folder)
{
    ProjectState state;
    if (const auto error = project::load (folder, state); error.isNotEmpty())
        return error;

    resetTracks();
    juce::StringArray problems;

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        const auto& t = state.tracks[(size_t) i];
        lanes[(size_t) i]->setState (t.noteValue, t.numSteps, t.stepMask, t.muted, t.volumeDb, t.pan, t.soloed);
        engine.setPitch (i, t.pitchSemitones, t.pitchCents);
        engine.setFilter (i, t.filterType, t.filterCutoff, t.filterResonance);
        engine.setEnvelope (i, t.envelope);
        lanes[(size_t) i]->setTrackName (t.name);
        trackNameChanged (i, t.name);

        if (t.sample == juce::File())
            continue;

        if (const auto error = engine.loadFile (i, t.sample); error.isNotEmpty())
        {
            problems.add ("Track " + juce::String (i + 1) + ": " + error);
            continue;
        }

        engine.setRegion (i, t.region);
        engine.setLooping (i, t.region.loop);
        engine.setStretch (i, t.stretchOn, t.stretchBeats);
        trackFiles[(size_t) i] = t.sample;
        lanes[(size_t) i]->setSampleName (t.sample.getFileNameWithoutExtension());
    }

    transport.setBpm (state.bpm);
    sequencer.setBpm (state.bpm);
    engine.setTempo (state.bpm);
    projectFolder = folder;
    settings.setLastProject (folder);
    selectTrack (0);
    loopEditor.sampleChanged();
    updateWindowTitle();

    if (! problems.isEmpty())
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Some samples could not be loaded",
                                                problems.joinIntoString ("\n"), {}, this);
    return {};
}

void MainComponent::openProject()
{
    fileChooser = std::make_unique<juce::FileChooser> ("Open a Sampler project", projectsFolder(), "*.sampler");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& chooser)
                              {
                                  auto folder = chooser.getResult();
                                  if (folder == juce::File())
                                      return;

                                  // Picking project.json inside the folder works too.
                                  if (folder.existsAsFile())
                                      folder = folder.getParentDirectory();

                                  if (const auto error = applyProject (folder); error.isNotEmpty())
                                      juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                              "Could not open project", error, {}, this);
                              });
}

void MainComponent::saveProject (bool chooseLocation)
{
    auto writeTo = [this] (const juce::File& folder)
    {
        if (const auto error = project::save (captureProject(), folder); error.isNotEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not save project",
                                                    error, {}, this);
            return;
        }

        // Point the tracks at the copies inside the project, so later saves
        // do not copy them again.
        ProjectState saved;
        if (project::load (folder, saved).isEmpty())
            for (int i = 0; i < sampler::kNumTracks; ++i)
                if (saved.tracks[(size_t) i].sample != juce::File())
                    trackFiles[(size_t) i] = saved.tracks[(size_t) i].sample;

        projectFolder = folder;
        settings.setLastProject (folder);
        updateWindowTitle();
    };

    if (! chooseLocation && projectFolder != juce::File())
    {
        writeTo (projectFolder);
        return;
    }

    const auto suggested = projectFolder != juce::File() ? projectFolder : projectsFolder().getChildFile ("Untitled.sampler");
    projectsFolder().createDirectory();

    fileChooser = std::make_unique<juce::FileChooser> ("Save Sampler project", suggested, "*.sampler");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                              [writeTo] (const juce::FileChooser& chooser)
                              {
                                  const auto chosen = chooser.getResult();
                                  if (chosen != juce::File())
                                      writeTo (project::withExtension (chosen));
                              });
}

void MainComponent::loadFilesIntoTracks (const juce::StringArray& files)
{
    // A .sampler project folder opens the project instead.
    for (const auto& f : files)
    {
        const juce::File file (juce::File::getCurrentWorkingDirectory().getChildFile (f.unquoted()));
        if (file.isDirectory() && file.hasFileExtension (project::extension))
        {
            if (const auto error = applyProject (file); error.isNotEmpty())
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not open project",
                                                        error, {}, this);
            return;
        }
    }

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
    constexpr int laneHeight = 62, laneGap = 8;
    auto lanesArea = area.removeFromBottom (sampler::kNumTracks * (laneHeight + laneGap));
    area.removeFromBottom (6);
    loopEditor.setBounds (area);

    for (auto& lane : lanes)
    {
        lanesArea.removeFromTop (laneGap);
        lane->setBounds (lanesArea.removeFromTop (laneHeight));
    }
}

// ---------------------------------------------------------------------------
// Export

namespace
{
// Renders on a worker thread behind a progress window with a Cancel button.
class ExportJob final : public juce::ThreadWithProgressWindow
{
public:
    ExportJob (exporter::Pattern p, exporter::Options o, juce::File f, juce::Component* owner)
        : juce::ThreadWithProgressWindow ("Exporting...", true, true, 10000, {}, owner),
          pattern (std::move (p)), options (o), file (std::move (f))
    {
        setStatusMessage ("Rendering " + exporter::mixFileFor (file, options.format).getFileName());
    }

    void run() override
    {
        error = exporter::exportPattern (pattern, options, file, result, [this] (double fraction)
        {
            setProgress (fraction);
            return ! threadShouldExit();
        });
    }

    void threadComplete (bool userPressedCancel) override
    {
        if (userPressedCancel || result.cancelled)
        {
            // exportPattern removed the partial files.
        }
        else if (error.isNotEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export failed", error);
        }
        else if (! result.files.isEmpty())
        {
            const auto mix = result.files.getFirst();
            juce::String text = "Saved " + mix.getFileName();
            if (result.files.size() > 1)
                text << " and " << (result.files.size() - 1) << (result.files.size() == 2 ? " stem" : " stems");
            text << " to " << mix.getParentDirectory().getFullPathName() << ".";

            if (result.clipped (options))
                text << "\n\nThe mix peaks at +" << juce::String (juce::Decibels::gainToDecibels (result.peak), 1)
                        << " dB, so it clips. Turn some tracks down, or export as 32-bit float WAV.";

            const auto box = juce::MessageBoxOptions()
                                 .withIconType (result.clipped (options) ? juce::MessageBoxIconType::WarningIcon
                                                                         : juce::MessageBoxIconType::InfoIcon)
                                 .withTitle ("Export finished")
                                 .withMessage (text)
                                 .withButton ("Show in Finder", 1)
                                 .withButton ("OK", 0);

            juce::AlertWindow::showAsync (box, [mix] (int choice)
            {
                if (choice == 1)
                    mix.revealToUser();
            });
        }

        delete this;
    }

private:
    exporter::Pattern pattern;
    exporter::Options options;
    juce::File file;
    exporter::Result result;
    juce::String error;
};
} // namespace

exporter::Pattern MainComponent::capturePattern() const
{
    exporter::Pattern p;
    p.bpm = transport.getBpm();

    for (int i = 0; i < sampler::kNumTracks; ++i)
    {
        auto& t = p.tracks[(size_t) i];
        const auto& lane = *lanes[(size_t) i];

        // Samples are immutable once loaded, so sharing them with the worker is safe.
        t.sample = engine.getSample (i);
        t.region = engine.getRegion (i);
        t.volumeDb = lane.getVolumeDb();
        t.pan = lane.getPan();
        t.pitchSemitones = engine.getPitchSemitones (i);
        t.pitchCents = engine.getPitchCents (i);
        t.filterType = engine.getFilterType (i);
        t.filterCutoff = engine.getFilterCutoff (i);
        t.filterResonance = engine.getFilterResonance (i);
        t.stretchOn = engine.isStretchOn (i);
        t.stretchBeats = engine.getStretchBeats (i);
        t.envelope = engine.getEnvelope (i);
        t.noteValue = lane.getNoteValue();
        t.numSteps = lane.getNumSteps();
        t.stepMask = lane.getStepMask();
        t.muted = lane.isMuted();
        t.soloed = lane.isSoloed();
        t.name = project::displayTrackName (i, lane.getTrackName());
    }

    return p;
}

void MainComponent::openExport()
{
    if (exportWindow != nullptr)
    {
        exportWindow->toFront (true);
        return;
    }

    auto content = std::make_unique<ExportComponent> (settings.getExportOptions(), [this] { return capturePattern(); });
    content->onExport = [this] (const exporter::Options& options)
    {
        settings.setExportOptions (options);
        if (exportWindow != nullptr)
            exportWindow->exitModalState (0);
        chooseExportFile (options);
    };
    content->onCancel = [this]
    {
        if (exportWindow != nullptr)
            exportWindow->exitModalState (0);
    };
    content->setSize (ExportComponent::preferredWidth, ExportComponent::preferredHeight);

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (content.release());
    options.dialogTitle = "Export Pattern";
    options.dialogBackgroundColour = getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.componentToCentreAround = this;

    exportWindow = options.launchAsync();
}

void MainComponent::chooseExportFile (const exporter::Options& options)
{
    const auto folder = settings.getExportFolder();
    folder.createDirectory();

    const auto name = projectFolder != juce::File() ? projectFolder.getFileNameWithoutExtension() : juce::String ("Pattern");
    const auto ext = juce::String (exporter::extension (options.format));
    const auto suggested = folder.getChildFile (name + ext);

    fileChooser = std::make_unique<juce::FileChooser> ("Export pattern as " + ext.substring (1).toUpperCase(), suggested,
                                                       options.format == exporter::Format::aiff ? "*.aif;*.aiff" : "*.wav");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this, options] (const juce::FileChooser& chooser)
                              {
                                  const auto chosen = chooser.getResult();
                                  if (chosen == juce::File())
                                      return;

                                  settings.setExportFolder (chosen.getParentDirectory());
                                  runExport (options, chosen);
                              });
}

void MainComponent::runExport (const exporter::Options& options, const juce::File& file)
{
    // The job deletes itself when it finishes.
    (new ExportJob (capturePattern(), options, file, this))->launchThread();
}
