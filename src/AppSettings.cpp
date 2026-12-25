#include "AppSettings.h"

#include "engine/Recorder.h"

namespace
{
const juce::Identifier recordBitDepthKey { "recordBitDepth" };
const juce::Identifier midiChannelKey { "midiChannel" };
const juce::Identifier audioDeviceStateKey { "audioDeviceState" };
const juce::Identifier recordingsFolderKey { "recordingsFolder" };

juce::String midiNoteKey (int track) { return "midiNoteTrack" + juce::String (track + 1); }
} // namespace

AppSettings::AppSettings (const juce::String& fileName)
{
    juce::PropertiesFile::Options options;
    options.applicationName = fileName;
    options.filenameSuffix = "settings";
    options.folderName = "Sampler";
    options.osxLibrarySubFolder = "Application Support";
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    appProperties.setStorageParameters (options);
}

juce::PropertiesFile& AppSettings::props() const
{
    return *appProperties.getUserSettings();
}

juce::File AppSettings::getLastProject() const
{
    const auto path = props().getValue ("lastProject");
    return path.isNotEmpty() ? juce::File (path) : juce::File();
}

void AppSettings::setLastProject (const juce::File& folder)
{
    props().setValue ("lastProject", folder == juce::File() ? juce::String() : folder.getFullPathName());
    props().saveIfNeeded();
}

int AppSettings::getRecordBitDepth() const
{
    const auto bits = props().getIntValue (recordBitDepthKey.toString(), 24);

    for (auto supported : supportedBitDepths)
        if (bits == supported)
            return bits;

    return 24;
}

void AppSettings::setRecordBitDepth (int bits)
{
    props().setValue (recordBitDepthKey.toString(), bits);
    props().saveIfNeeded();
}

sampler::MidiMap AppSettings::getMidiMap() const
{
    sampler::MidiMap map;

    for (int i = 0; i < sampler::kNumTracks; ++i)
        map.notes[(size_t) i] = juce::jlimit (0, 127, props().getIntValue (midiNoteKey (i), map.notes[(size_t) i]));

    map.channel = juce::jlimit (0, 16, props().getIntValue (midiChannelKey.toString(), 0));
    return map;
}

void AppSettings::setMidiMap (const sampler::MidiMap& map)
{
    for (int i = 0; i < sampler::kNumTracks; ++i)
        props().setValue (midiNoteKey (i), map.notes[(size_t) i]);

    props().setValue (midiChannelKey.toString(), map.channel);
    props().saveIfNeeded();
}

exporter::Options AppSettings::getExportOptions() const
{
    exporter::Options o;
    o.format = props().getValue ("exportFormat") == "aiff" ? exporter::Format::aiff : exporter::Format::wav;

    const auto bits = props().getIntValue ("exportBitDepth", o.bitDepth);
    if (exporter::bitDepthsFor (o.format).contains (bits))
        o.bitDepth = bits;

    const auto rate = props().getDoubleValue ("exportSampleRate", o.sampleRate);
    if (rate >= 8000.0 && rate <= 192000.0)
        o.sampleRate = rate;

    const auto bars = props().getIntValue ("exportBars", 0);
    o.bars = bars <= 0 ? 0 : sampler::clampExportBars (bars);
    o.stems = props().getBoolValue ("exportStems", false);
    o.ringOut = props().getBoolValue ("exportRingOut", false);
    return o;
}

void AppSettings::setExportOptions (const exporter::Options& o)
{
    props().setValue ("exportFormat", o.format == exporter::Format::aiff ? "aiff" : "wav");
    props().setValue ("exportBitDepth", o.bitDepth);
    props().setValue ("exportSampleRate", o.sampleRate);
    props().setValue ("exportBars", o.bars);
    props().setValue ("exportStems", o.stems);
    props().setValue ("exportRingOut", o.ringOut);
    props().saveIfNeeded();
}

juce::File AppSettings::getExportFolder() const
{
    const auto path = props().getValue ("exportFolder");
    if (path.isNotEmpty() && juce::File::isAbsolutePath (path) && juce::File (path).isDirectory())
        return juce::File (path);

    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Sampler").getChildFile ("Exports");
}

void AppSettings::setExportFolder (const juce::File& folder)
{
    props().setValue ("exportFolder", folder.getFullPathName());
    props().saveIfNeeded();
}

juce::File AppSettings::getRecordingsFolder() const
{
    return Recorder::resolveRecordingsFolder (props().getValue (recordingsFolderKey.toString()));
}

void AppSettings::setRecordingsFolder (const juce::File& folder)
{
    // Choosing the default folder clears the setting, so it follows the
    // default if that ever moves.
    const bool isDefault = folder == juce::File() || folder == Recorder::getDefaultRecordingsFolder();
    props().setValue (recordingsFolderKey.toString(), isDefault ? juce::String() : folder.getFullPathName());
    props().saveIfNeeded();
}

bool AppSettings::isChosenRecordingsFolderMissing() const
{
    const auto saved = props().getValue (recordingsFolderKey.toString());
    return saved.isNotEmpty() && ! (juce::File::isAbsolutePath (saved) && juce::File (saved).isDirectory());
}

std::unique_ptr<juce::XmlElement> AppSettings::getAudioDeviceState() const
{
    return props().getXmlValue (audioDeviceStateKey.toString());
}

void AppSettings::setAudioDeviceState (const juce::XmlElement* state)
{
    props().setValue (audioDeviceStateKey.toString(), state);
    props().saveIfNeeded();
}
