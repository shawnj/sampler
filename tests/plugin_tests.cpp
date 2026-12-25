// Tests for the plugin's processor, played the way a host does it.

#include "plugin/PluginProcessor.h"

#include <cmath>
#include <cstdio>
#include <thread>

static int failures = 0;

#define CHECK(cond)                                                       \
    do                                                                    \
    {                                                                     \
        if (! (cond))                                                     \
        {                                                                 \
            std::printf ("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                   \
        }                                                                 \
    } while (false)

static bool near (double a, double b, double eps = 1e-3) { return std::abs (a - b) < eps; }

constexpr double rate = 48000.0;
constexpr int blockSize = 480;

// The bytes of a WAV file: half a second at a constant level.
static std::shared_ptr<const juce::MemoryBlock> makeWav (float level)
{
    juce::AudioBuffer<float> audio (1, (int) rate / 2);
    for (int i = 0; i < audio.getNumSamples(); ++i)
        audio.setSample (0, i, level);

    auto bytes = std::make_shared<juce::MemoryBlock>();
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (*bytes, false);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (1).withBitsPerSample (24));
    CHECK (writer != nullptr && writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
    writer.reset();
    return bytes;
}

static juce::File named (const juce::String& name)
{
    return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name); // never written
}

// A host with a transport that runs from beat 0.
struct Host final : private juce::AudioPlayHead
{
    explicit Host (SamplerProcessor& p, bool allOutputs = false) : processor (p)
    {
        if (allOutputs)
            CHECK (processor.enableAllBuses());
        processor.setPlayHead (this);
        processor.setRateAndBufferSizeDetails (rate, blockSize);
        processor.prepareToPlay (rate, blockSize);
    }

    ~Host() override { processor.setPlayHead (nullptr); }

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying (playing);
        info.setBpm (bpm);
        info.setPpqPosition (beat);
        return info;
    }

    // Runs numBlocks and returns every output channel.
    juce::AudioBuffer<float> run (int numBlocks, juce::MidiBuffer midi = {})
    {
        juce::AudioBuffer<float> all (processor.getTotalNumOutputChannels(), numBlocks * blockSize);
        for (int b = 0; b < numBlocks; ++b)
        {
            juce::AudioBuffer<float> block (all.getNumChannels(), blockSize);
            processor.processBlock (block, midi);
            midi.clear();
            for (int ch = 0; ch < all.getNumChannels(); ++ch)
                all.copyFrom (ch, b * blockSize, block, ch, 0, blockSize);
            if (playing)
                beat += blockSize * bpm / 60.0 / rate;
        }
        return all;
    }

    SamplerProcessor& processor;
    bool playing = false;
    double bpm = 120.0, beat = 0.0;
};

static juce::AudioProcessorParameter* parameter (SamplerProcessor& p, const juce::String& id)
{
    for (auto* candidate : p.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (candidate); withId != nullptr && withId->paramID == id)
            return candidate;
    CHECK (false);
    return nullptr;
}

static void testFollowsTransport()
{
    SamplerProcessor p;
    Host host (p);
    CHECK (p.session.loadSampleData (0, makeWav (0.5f), named ("kick.wav")).isEmpty());
    p.session.setPattern (0, sampler::NoteValue::quarter, 4, 0b0010u); // beat 2 of the bar

    CHECK (near (host.run (100).getMagnitude (0, 0, 48000), 0.0)); // stopped: silent

    host.playing = true;
    auto out = host.run (100); // one second = 2 beats
    CHECK (near (out.getMagnitude (0, 0, 24000), 0.0));
    CHECK (near (out.getSample (0, 24100), 0.5));
    CHECK (near (p.session.getBpm(), 120.0));

    // Stopping the host cuts the sound.
    host.beat = 1.0;
    host.run (2);
    host.playing = false;
    out = host.run (10);
    CHECK (near (out.getMagnitude (0, 1000, 3000), 0.0));

    // At another tempo the step moves with the beat.
    host.bpm = 60.0;
    host.beat = 0.0;
    host.playing = true;
    out = host.run (110);
    CHECK (near (out.getMagnitude (0, 0, 48000), 0.0) && near (out.getSample (0, 48100), 0.5));

    // Pattern off: only MIDI plays.
    p.session.sequencer.setPatternOn (false);
    host.run (100);
    host.beat = 0.0;
    CHECK (near (host.run (110).getMagnitude (0, 0, 52000), 0.0));
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (3, 36, 1.0f), 123);
    out = host.run (1, midi);
    CHECK (near (out.getMagnitude (0, 0, 123), 0.0) && near (out.getSample (0, 300), 0.5));
}

static void testMidiMapping()
{
    SamplerProcessor p;
    Host host (p);
    CHECK (p.session.loadSampleData (1, makeWav (0.5f), named ("snare.wav")).isEmpty());

    sampler::MidiMap map;
    map.channel = 10;
    map.notes[1] = 60;
    p.session.setMidiMap (map);

    auto play = [&] (int channel, int note)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (channel, note, 1.0f), 0);
        const bool heard = host.run (2, midi).getMagnitude (0, 0, blockSize) > 0.1f;
        p.reset();
        host.run (5);
        return heard;
    };
    CHECK (play (10, 60));
    CHECK (! play (10, 37));
    CHECK (! play (1, 60));
}

static void testTrackOutputs()
{
    SamplerProcessor p;
    CHECK (p.getBusCount (false) == 7);
    CHECK (p.getTotalNumOutputChannels() == 2); // only the main one until the host asks for more

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 36, 1.0f), 0);
    midi.addEvent (juce::MidiMessage::noteOn (1, 38, 1.0f), 0);

    CHECK (p.session.loadSampleData (0, makeWav (0.5f), named ("a.wav")).isEmpty());
    CHECK (p.session.loadSampleData (2, makeWav (0.25f), named ("b.wav")).isEmpty());
    p.setOwnOutput (2, true);
    {
        Host host (p); // this host does not use track 3's output: it stays in the mix
        CHECK (near (host.run (1, midi).getSample (0, 400), 0.75));
    }

    Host host (p, true);
    CHECK (p.getTotalNumOutputChannels() == 14);
    const auto out = host.run (1, midi);
    CHECK (near (out.getSample (0, 400), 0.5) && near (out.getSample (1, 400), 0.5));
    CHECK (near (out.getSample (6, 400), 0.25) && near (out.getSample (7, 400), 0.25));
    CHECK (near (out.getMagnitude (2, 0, blockSize), 0.0)); // track 1 has not been sent to its own output
}

static void testParameters()
{
    SamplerProcessor p;
    CHECK (p.getParameters().size() == 12 * sampler::kNumTracks);

    // Every parameter reads back what was set, and starts at its default.
    for (auto* param : p.getParameters())
    {
        CHECK (near (param->getValue(), param->getDefaultValue()));
        for (const float v : { 0.0f, 1.0f, 0.3f })
        {
            param->setValue (v);
            const float expected = param->isBoolean() ? (v >= 0.5f ? 1.0f : 0.0f) : v;
            CHECK (near (param->getValue(), expected, 0.03));
            // Text converts back to the same value.
            const auto text = param->getText (param->getValue(), 64);
            CHECK (near (param->getValueForText (text), param->getValue(), 0.01));
        }
        param->setValue (param->getDefaultValue());
    }

    // They control the same thing as the window.
    parameter (p, "t4_mute")->setValue (1.0f);
    CHECK (p.session.isMuted (3));
    p.session.setMix (3, -60.0f, 1.0f);
    CHECK (near (parameter (p, "t4_volume")->getValue(), 0.0));
    CHECK (near (parameter (p, "t4_pan")->getValue(), 1.0));
}

// Counts what a host hears about parameters.
struct HostListener final : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override { ++changes; }
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override { ++begins; }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int) override { ++ends; }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override { dirty += d.nonParameterStateChanged ? 1 : 0; }
    int changes = 0, begins = 0, ends = 0, dirty = 0;
};

static void testTellsHostAboutEdits()
{
    SamplerProcessor p;
    HostListener host;
    p.addListener (&host);

    p.tellHostAboutEdits (true);
    CHECK (host.changes == 0 && host.dirty == 0);

    p.session.setMix (0, -6.0f, 0.0f); // in the window
    p.tellHostAboutEdits (true);
    CHECK (host.changes == 1 && host.begins == 1 && host.ends == 1 && host.dirty == 0);

    parameter (p, "t1_pan")->setValue (0.9f); // by the host: nothing to tell
    p.tellHostAboutEdits (true);
    CHECK (host.changes == 1 && host.dirty == 0);

    p.session.setPattern (0, sampler::NoteValue::sixteenth, 16, 1u);
    p.tellHostAboutEdits (true);
    p.tellHostAboutEdits (true);
    CHECK (host.changes == 1 && host.dirty == 1);

    // Restoring a state is the host's own doing.
    juce::MemoryBlock state;
    SamplerProcessor().getStateInformation (state);
    p.setStateInformation (state.getData(), (int) state.getSize());
    p.tellHostAboutEdits (true);
    CHECK (host.changes == 1 && host.dirty == 1);
    p.removeListener (&host);
}

static void testSaveAndRestore()
{
    juce::MemoryBlock state;
    {
        SamplerProcessor p;
        CHECK (p.session.loadSampleData (0, makeWav (0.5f), named ("My kick.wav")).isEmpty());
        CHECK (p.session.loadSampleData (5, makeWav (0.25f), named ("hat.wav")).isEmpty());
        p.session.setPattern (0, sampler::NoteValue::eighth, 8, 0x55u);
        p.session.setMix (0, -3.0f, -0.5f);
        p.session.setSoloed (0, true);
        p.session.setTrackName (0, "Kick");
        p.session.engine.setRegion (0, { 100.0, 20000.0, 200.0, 10000.0, true });
        p.session.engine.setLooping (0, true);
        p.session.engine.setStretch (0, true, 2.0);
        p.session.sequencer.setPatternOn (false);
        sampler::MidiMap map;
        map.channel = 4;
        map.notes[5] = 99;
        p.session.setMidiMap (map);
        p.setOwnOutput (5, true);
        p.editorWidth = 900;
        p.getStateInformation (state);
    }

    // The samples come back from the state alone: their files never existed.
    SamplerProcessor p;
    p.setStateInformation (state.getData(), (int) state.getSize());
    const auto lane = p.session.getLane (0);
    CHECK (p.session.engine.getSample (0) != nullptr && p.session.engine.getSample (5) != nullptr);
    CHECK (p.session.engine.getSample (1) == nullptr);
    CHECK (lane.sampleFile.getFileName() == "My kick.wav" && lane.name == "Kick");
    CHECK (lane.noteValue == sampler::NoteValue::eighth && lane.numSteps == 8 && lane.stepMask == 0x55u);
    CHECK (lane.soloed && near (lane.volumeDb, -3.0) && near (lane.pan, -0.5));
    CHECK (near (p.session.engine.getRegion (0).start, 100.0) && p.session.engine.isLooping (0));
    CHECK (p.session.engine.isStretchOn (0) && near (p.session.engine.getStretchBeats (0), 2.0));
    CHECK (! p.session.sequencer.isPatternOn());
    CHECK (p.session.getMidiMap().channel == 4 && p.session.getMidiMap().notes[5] == 99);
    CHECK (p.hasOwnOutput (5) && ! p.hasOwnOutput (0));
    CHECK (p.editorWidth == 900);

    // Saving again gives the same bytes.
    juce::MemoryBlock again;
    p.getStateInformation (again);
    CHECK (again == state);

    // A project saved from the plugin gets real sample files.
    const auto folder = named ("sampler-plugin-test-" + juce::String (juce::Random::getSystemRandom().nextInt64()) + ".sampler");
    CHECK (project::save (p.session.capture(), folder).isEmpty());
    CHECK (folder.getChildFile ("samples").getChildFile ("My kick.wav").getSize() == (juce::int64) makeWav (0.5f)->getSize());
    ProjectState project;
    CHECK (project::load (folder, project).isEmpty());
    CHECK (SamplerSession().apply (project).isEmpty());
    folder.deleteRecursively();

    // Rubbish, and states cut short anywhere, must not crash. Rubbish changes nothing.
    juce::MemoryBlock rubbish (64, true);
    p.setStateInformation (rubbish.getData(), (int) rubbish.getSize());
    p.setStateInformation (nullptr, 0);
    CHECK (p.session.getLane (0).name == "Kick");
    for (size_t size = 0; size < state.getSize(); size += state.getSize() / 40 + 1)
        p.setStateInformation (state.getData(), (int) size);
}

static void testRestoringOnAnotherThread()
{
    // Hosts may do this while the audio runs and the window is open.
    SamplerProcessor source, p;
    CHECK (source.session.loadSampleData (0, makeWav (0.5f), named ("kick.wav")).isEmpty());
    source.session.setPattern (0, sampler::NoteValue::sixteenth, 16, 0xffffu);
    juce::MemoryBlock state;
    source.getStateInformation (state);

    std::atomic<bool> done { false };
    std::thread restorer ([&]
    {
        for (int i = 0; i < 50; ++i)
        {
            p.setStateInformation (state.getData(), (int) state.getSize());
            juce::MemoryBlock saved;
            p.getStateInformation (saved);
        }
        done = true;
    });

    Host host (p);
    host.playing = true;
    while (! done)
    {
        host.run (1);
        p.tellHostAboutEdits();
    }
    restorer.join();
    CHECK (host.run (20).getMagnitude (0, 0, 20 * blockSize) > 0.4f);
}

static void testWindowSize()
{
    SamplerProcessor p;
    {
        const std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        CHECK (editor->getWidth() == 1100 && editor->getHeight() == 860);
        editor->setSize (880, 688);
    }
    const std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor()); // reopened
    CHECK (editor->getWidth() == 880 && editor->getHeight() == 688);
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    testFollowsTransport();
    testMidiMapping();
    testTrackOutputs();
    testParameters();
    testTellsHostAboutEdits();
    testSaveAndRestore();
    testRestoringOnAnotherThread();
    testWindowSize();

    if (failures == 0)
        std::printf ("All plugin tests passed\n");

    return failures == 0 ? 0 : 1;
}
