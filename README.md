# Sampler

A 6-track sampler and step sequencer for Apple silicon Macs, as an app and as a VST3 plugin for your DAW. Built with C++20 and [JUCE](https://juce.com).

![Sampler with a six-track drum pattern loaded and the kick's waveform open in the loop editor](docs/screenshot.png)

## Features

- 6 sample tracks, loaded from WAV or AIFF files or recorded from an audio input
- A loop editor per track with start, end and loop markers, plus one-shot or loop playback
- Per-track volume and pan knobs, an editable track name, and mute and solo buttons on each lane
- Per-track pitch (-24 to +24 semitones, plus fine tune in cents) and a filter (low-pass, high-pass or band-pass, with cutoff and resonance)
- Per-track amplitude envelope (ADSR): Attack, Decay, Sustain and Release dials
- Stretch to BPM: time-stretch a track's sample or loop, keeping its pitch, so it plays in time at the project tempo
- A drum player with one lane per track. Each lane has its own note value (1/4, 1/8 or 1/16), a pattern length of 1 or 2 bars, and a step count (1 to 32) for custom lengths.
- A BPM transport (Space to play or stop) that keeps every lane in sync
- Recording from an audio input at a chosen bit depth and sample rate, into a recordings folder you can change
- Save and open projects (`.sampler` folders that hold their samples)
- Export the pattern to WAV or AIFF: a stereo mix, plus optional stems (one file per track)
- MIDI input: notes 36 to 41 (C1 to F1) trigger Tracks 1 to 6 by default. You can change the mapping in Settings.
- A VST3 instrument plugin that follows your DAW's tempo and transport, with automation and optional separate track outputs
- A Settings window for the audio input and output device, input channels, sample rate, buffer size, recording bit depth and MIDI input devices

### Status

| Version | Scope | State |
| --- | --- | --- |
| v0.1 | App shell, Settings window, MIDI input, lane editor with playheads, CI | Done |
| v0.2 | WAV/AIFF import, waveform view, start/end/loop markers, playback, MIDI triggering | Done |
| v0.3 | Sequencer playback of the lanes, per-lane mute | Done |
| v0.4 | Recording from audio input | Done |
| v0.5 | Save/open projects, reopen last project | Done |
| Since v0.5 | App icon, volume/pan knobs, track names, pitch and filter, 6 tracks, export, 1 or 2 bar lanes, choosable recordings folder, Stretch to BPM | Done |
| v0.13 | VST3 plugin | Done |

## Using it

- **Load a sample:** select a track tab and click **Load**, or drag a WAV or AIFF file onto the window. Dropping a file on a lane loads it into that lane's track.
- **Set the region:** drag the blue Start and End markers, which sit along the bottom of the waveform.
- **Loop:** turn on **Loop** to show the orange Loop Start and Loop End markers along the top. In loop mode, the track plays from Start to Loop End, then repeats the shaded loop.
- **Volume, pan and names:** each lane has **Vol** and **Pan** knobs. Hover over a knob to see its value in the caption, and double-click it to reset (0 dB or centre). Double-click a lane's name to rename the track.
- **Pitch and filter:** under the track's toolbar, **Pitch** shifts the track in semitones and **Fine** in cents. Pitch works like a classic sampler, so higher also plays shorter. Pick a **Filter** type, then set **Cutoff** and **Res** (resonance). Changes apply while the track plays and glide smoothly, and double-clicking a knob resets it.
- **Envelope (ADSR):** beside the filter, **Attack** fades each hit in, **Decay** then lowers it to the **Sustain** level, and **Release** fades it out. In Loop mode the release starts at note-off (a MIDI note-off, or pressing Preview again); in one-shot mode, which has no note-off, the release instead fades out the end of the sample so it reaches silence exactly at End. The defaults (0 ms attack, 100% sustain, 0 ms release) leave a sound unchanged. Mute and solo still cut a sound at once, whatever the release.
- **Stretch to BPM:** turn on **Stretch to BPM** and pick how many beats the sample lasts (the app guesses from its length and the project tempo). In Loop mode that is the loop, from Loop Start to Loop End; in one-shot mode it is Start to End. The track is then time-stretched, keeping its pitch, so those beats fit the project BPM, and it follows BPM changes. The line beside it shows the sample's own tempo and the playback speed. With it on, **Pitch** no longer changes the length. Stretching is best within about 0.75x to 1.5x speed and is limited to 4x either way. A new stretch takes a moment to render after a change; until then the previous one keeps playing.
- **Play:** click **Preview**, or play the track's MIDI note (36 to 41 by default). In loop mode, MIDI note-off or a second click of Preview stops the loop.
- **Program a beat:** click steps in a lane to turn them on, or drag across steps to paint several. Set each lane's note value (4ths, 8ths, 16ths) and length (**1 bar** or **2 bars**), then press **Play**. Switching a lane from 1 to 2 bars copies bar 1 into bar 2 so you can vary it; switching back to 1 bar keeps bar 1. A line in the grid marks where bar 2 starts. You can also set the step count by hand, which shows the length as **Custom**. Lanes with different lengths cycle independently, so a 3-step lane against a 16-step lane gives a polyrhythm. **M** mutes a lane. **S** solos it: while any lane is soloed, only soloed lanes play, and the others dim. Mute wins, so a lane that is both muted and soloed stays silent. Mute and solo take effect at once: a sound still ringing on a lane that drops out fades out straight away.
- **Record:** choose your input device and channels, sample rate and bit depth in **Settings**, select a track, and click **Rec**. The button shows the elapsed time. Click it again to stop, and the take loads into that track, ready to trim and loop. Takes are saved as WAV files in `~/Music/Sampler/Recordings` by default. To save them somewhere else, click **Change…** next to the folder in **Settings**; the choice is remembered, and if that folder goes missing (for example an unplugged drive) recordings go to the default folder until it is back. **Show in Finder** opens the current folder. The first time you record, macOS asks for microphone access.
- **Projects:** use **Project** > New, Open, Save or Save As, or press Cmd+N, Cmd+O, Cmd+S or Cmd+Shift+S. A project is a `Name.sampler` folder (by default in `~/Music/Sampler/Projects`) holding `project.json` and copies of its samples. Copying the folder to another Mac takes everything with it. It saves samples, Start/End and loop markers, loop mode, lane patterns, note values, step counts, mutes, solos, volume, pan, track names, pitch, filter settings, envelopes, Stretch to BPM and BPM for all six tracks. Projects saved with four tracks open with Tracks 5 and 6 empty. The last project reopens when you start the app.
- **Export:** click **Export** to render the pattern to a file. Pick WAV or AIFF, 16-bit, 24-bit or 32-bit, a sample rate, and a length: **One full pattern cycle** (until every lane is back at its first step, so the file loops seamlessly) or a number of bars (1 to 64). Turn on **stems** to also write one file per track that plays, named like `Beat - 2 Snare.wav`. Turn on **ring out** to let the last hits finish past the end. Export renders offline at the project BPM with volume, pan, pitch, filter, envelopes, Stretch to BPM, mutes and solos applied (a lane left out by solo is not in the mix and gets no stem), so it works while the app plays and sounds the same. Exports go to `~/Music/Sampler/Exports` by default. If the mix peaks above 0 dB in a 16-bit or 24-bit file, the app warns you; 32-bit float WAV never clips.
- **Play/Stop:** press Space.
- **Tempo:** change the BPM at any time; lanes stay in sync.
- **Open files at launch:** `open -a Sampler --args a.wav b.wav` loads up to six files into Tracks 1 to 6.

## Using the plugin

![The Sampler plugin, with Pattern on and the tempo from the DAW at the top right](docs/plugin-screenshot.png)

The plugin has the same tracks, lanes and loop editor as the app. Add it to a MIDI or instrument track. These things differ:

- **Transport:** the lanes follow your DAW's play position, loop and tempo, so there is no Play or BPM. Steps line up with the start of the song. Stopping the DAW stops the sound.
- **Pattern on/off:** turn the pattern off to play the tracks only from MIDI notes (36 to 41, C1 to F1, by default). MIDI notes also play while the pattern is on.
- **Automation:** volume, pan, mute, solo, pitch, fine tune, cutoff, resonance and the envelope of every track appear in your DAW as `T1 Volume`, `T1 Pan` and so on. In Ableton Live, click **Configure** on the device and move a knob to add it.
- **Separate outputs:** in the plugin's **Settings**, give a track its own output to process it on its own in your DAW. It then leaves the main mix. In Ableton Live, add an audio track and set **Audio From** to the Sampler track, then pick the output below it.
- **Saving:** everything, including the samples, is saved inside your DAW project, so you can move or delete the original files. The plugin tells you when the samples pass 50 MB. **Project** still opens and saves `.sampler` folders, to swap work with the app.
- **Recording:** record in your DAW or in the app, then load the file.
- **Window size:** drag the bottom right corner.

## Install a build

Every merged pull request publishes a new GitHub Release with the DMG attached, so the easiest way to get the latest build is the **Releases** page of this repository: open the newest release and download `Sampler-<version>.dmg`.

Pull requests that are still open also build a DMG. To get one, open the run under **Actions** and download the **Sampler-macOS** artifact. GitHub delivers it as a zip file; unzip it to get the DMG.

The DMG holds the app, the plugin and a short install guide.

### The app

The app is not signed with an Apple Developer ID, so macOS blocks it the first time you open it. After you drag it to Applications, use either of these to open it:

- In Terminal, run `xattr -dr com.apple.quarantine /Applications/Sampler.app` once. This also fixes an "app is damaged" message.
- Or try to open the app once, then go to **System Settings > Privacy & Security** and click **Open Anyway** next to the message about Sampler.

On macOS 15 and later, right-clicking the app and choosing **Open** no longer bypasses this check.

### The VST3 plugin

1. Quit your DAW, then drag `Sampler.vst3` from the DMG into `~/Library/Audio/Plug-Ins/VST3`. In Finder, press Cmd+Shift+G to go there. If the folder does not exist, create it.
2. The plugin is not signed either, and **Open Anyway** is not reliable for plugins. In Terminal, run `xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/Sampler.vst3`. Do this again after each update.
3. Open your DAW and rescan its plugins. In Ableton Live, turn on **Use VST3 Plug-In System Folders** under **Plug-Ins** in Live's settings. Sampler is listed under **Plug-Ins**; Live's own instrument of the same name is a different one.

The plugin needs a DAW that supports VST3 and runs natively on Apple silicon, not under Rosetta. Logic Pro and GarageBand do not support VST3.

### Releases and version numbers

Each merge to `main` gets the next tag in the form `vMAJOR.MINOR.N`:

- `MAJOR.MINOR` comes from `project(Sampler VERSION ...)` in `CMakeLists.txt` (currently `0.13`).
- `N` counts up by one with every merge: `v0.13.0`, `v0.13.1`, `v0.13.2`, and so on.
- To start a new series, change the version in `CMakeLists.txt` (for example to `0.14.0`). The next merge is then released as `v0.14.0`.
- The version of the app and the plugin (in Finder's Get Info) is set to the same number when CI builds it, so you never edit the version by hand for each pull request. Local builds show the version from `CMakeLists.txt`.

The release notes list the pull requests merged since the previous release. You can still release by hand by pushing a tag (for example `git tag v1.0.0 && git push --tags`); that release uses your tag as is.

## Build from source

You need macOS 13 or later on Apple silicon, Xcode 15 or later (or the Command Line Tools), and CMake 3.25 or later (`brew install cmake`).

```sh
git clone https://github.com/shawnj/sampler.git ~/repos/sampler
cd ~/repos/sampler

# Command-line build. The first configure downloads JUCE and Signalsmith Stretch (about 1 minute).
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j
open build/Sampler_artefacts/Release/Sampler.app
# The plugin is build/SamplerPlugin_artefacts/Release/VST3/Sampler.vst3

# Run the unit tests
ctest --test-dir build --output-on-failure
```

To debug in Xcode, generate an Xcode project instead:

```sh
cmake -S . -B build-xcode -G Xcode
open build-xcode/Sampler.xcodeproj
```

To use a local JUCE checkout instead of downloading one, add `-DJUCE_SOURCE_DIR=/path/to/JUCE` when you configure.

## Project layout

```text
src/         App entry point, main window, persistent settings
src/core/    Code with no JUCE dependency (timing, MIDI mapping, sequencer, mixer, pitch/filter, envelope, pattern length, time-stretch), unit tested
src/engine/  Audio engine, recorder and offline pattern exporter
src/ui/      Transport bar, loop editor, lanes, Settings and Export windows
src/project/ Project save/load (.sampler folders)
src/plugin/  VST3 plugin: the processor, its automation parameters and its window
src/session/ One sampler instance's state and playback, with no UI (the window shows and edits it)
tests/       Unit tests for src/core, recorder round trips (WAV at 16/24/32-bit), export, project save/load, sessions, and the plugin's processor
assets/icon/ App icon: icon.svg source, icon-1024.png (used by the build), Sampler.icns
tools/       make_icon.py regenerates the icon PNG and .icns from icon.svg
.github/     CI: build, test, validate the plugin and package a DMG on macos-15; release it on merge
```

## License

This project is licensed under the GNU Affero General Public License v3, the same open-source license that JUCE is used under here. See [LICENSE](LICENSE).

Time-stretching uses [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) and [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear), both MIT licensed. The plugin uses Steinberg's VST 3 SDK, as included in JUCE, which is also [MIT licensed](https://github.com/steinbergmedia/vst3sdk/blob/master/LICENSE.txt).
