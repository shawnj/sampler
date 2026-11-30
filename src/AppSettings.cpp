#include "AppSettings.h"

namespace
{
const juce::Identifier recordBitDepthKey { "recordBitDepth" };
const juce::Identifier midiChannelKey { "midiChannel" };
const juce::Identifier audioDeviceStateKey { "audioDeviceState" };

juce::String midiNoteKey (int track) { return "midiNoteTrack" + juce::String (track + 1); }
} // namespace

AppSettings::AppSettings()
{
    juce::PropertiesFile::Options options;
    options.applicationName = "Sampler";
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

std::unique_ptr<juce::XmlElement> AppSettings::getAudioDeviceState() const
{
    return props().getXmlValue (audioDeviceStateKey.toString());
}

void AppSettings::setAudioDeviceState (const juce::XmlElement* state)
{
    props().setValue (audioDeviceStateKey.toString(), state);
    props().saveIfNeeded();
}
