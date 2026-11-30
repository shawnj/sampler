#pragma once

#include "MidiMap.h"
#include "engine/PatternExporter.h"

#include <juce_data_structures/juce_data_structures.h>

// Persistent app preferences, stored in
// ~/Library/Application Support/Sampler/Sampler.settings on macOS.
class AppSettings
{
public:
    AppSettings();

    // The project that was open when the app last quit (invalid if none).
    juce::File getLastProject() const;
    void setLastProject (const juce::File& folder);

    // Bit depth used when recording from the audio input: 16, 24 or 32 (float).
    int getRecordBitDepth() const;
    void setRecordBitDepth (int bits);

    sampler::MidiMap getMidiMap() const;
    void setMidiMap (const sampler::MidiMap& map);

    // The choices made in the Export window last time, and where files went.
    exporter::Options getExportOptions() const;
    void setExportOptions (const exporter::Options& options);
    juce::File getExportFolder() const;
    void setExportFolder (const juce::File& folder);

    // Audio/MIDI device setup as produced by AudioDeviceManager::createStateXml().
    std::unique_ptr<juce::XmlElement> getAudioDeviceState() const;
    void setAudioDeviceState (const juce::XmlElement* state);

    static constexpr int supportedBitDepths[] { 16, 24, 32 };

private:
    juce::PropertiesFile& props() const;

    mutable juce::ApplicationProperties appProperties;
};
