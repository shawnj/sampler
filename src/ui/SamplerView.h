#pragma once

#include "AppSettings.h"
#include "engine/PatternExporter.h"
#include "session/SamplerSession.h"
#include "ui/LaneRow.h"
#include "ui/LoopEditor.h"
#include "ui/TransportBar.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>

// The sampler's window content, shared by the app and the plugin: transport
// bar, track tabs, loop editor and the six drum-player lanes. It shows and
// edits a SamplerSession, and has the project and export commands.
//
// In a plugin the host plays, sets the tempo and may automate the controls, so
// the view has no Play, BPM or Rec and keeps its controls up to date.
class SamplerView final : public juce::Component,
                          public juce::FileDragAndDropTarget,
                          private juce::Timer
{
public:
    enum class Mode
    {
        app,
        plugin
    };

    SamplerView (SamplerSession& session, AppSettings& settings, Mode mode);
    ~SamplerView() override;

    static constexpr int defaultWidth = 1100, defaultHeight = 860;

    // The Settings button.
    std::function<void()> onSettings;
    // A project was opened, saved or closed (then the folder is invalid).
    std::function<void (const juce::File& folder)> onProjectChanged;

    TransportBar& getTransport() { return transport; }
    int getSelectedTrack() const { return selectedTrack; }

    void loadIntoTrack (int track, const juce::File& file);

    // Loads up to six files into Tracks 1-6, in order, or opens a .sampler
    // project folder (command line / Finder "Open With").
    void loadFilesIntoTracks (const juce::StringArray& files);

    // Opens a project folder. Returns an error message, or empty on success.
    juce::String applyProject (const juce::File& folder);

    // The app's keyboard shortcuts. Returns true if key was one.
    bool handleShortcut (const juce::KeyPress& key);

    void paint (juce::Graphics& g) override;
    void resized() override;
    void parentHierarchyChanged() override;
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    void timerCallback() override;
    void showHostChanges();

    void selectTrack (int index);
    void loadSample();
    void showTrackName (int track);
    void previewTrack();
    void warnAboutSize();
    // Export
    void openExport();
    void chooseExportFile (const exporter::Options& options);
    void runExport (const exporter::Options& options, const juce::File& file);
    // Projects
    void showProjectMenu (juce::Component& button);
    void newProject();
    void openProject();
    void saveProject (bool chooseLocation);
    void projectChanged();
    void resetTracks();
    void showSession();
    void showSoloState();
    void updateWindowTitle();

    static constexpr int64_t largeSampleBytes = 50 * 1024 * 1024;

    SamplerSession& session;
    AppSettings& settings;
    const Mode mode;

    TransportBar transport;
    std::array<juce::TextButton, sampler::kNumTracks> trackTabs;
    LoopEditor loopEditor;
    std::array<std::unique_ptr<LaneRow>, sampler::kNumTracks> lanes;
    int selectedTrack = 0;
    int shownGeneration = -1;
    bool warnedAboutSize = false;

    juce::Component::SafePointer<juce::DialogWindow> exportWindow;
    std::unique_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<juce::ThreadWithProgressWindow> exportJob;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplerView)
};
