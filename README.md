# Mode3

Mode3 is a three-voice varispeed looper for macOS, Windows and Linux. Capture a passage from an audio track or open a file, select a loop, then play it back at three independent speeds. Each voice has its own pitch, direction, level, pan, mute, Scrambler and filter.

[Install Mode3](#install-version-050) · [Make a loop](#make-a-loop) · [Record a live performance](#record-a-live-performance) · [Render a WAV](#get-the-processed-loop-back-into-your-project)

![Mode3 showing a shared loop with three playheads and independent voice controls](docs/Mode3.png)

## Install version 0.5.0

Choose the package for your operating system. Each includes a standalone player. You can use the plug-in without installing any development tools.

| Host | Format | Package |
| --- | --- | --- |
| Logic Pro or GarageBand on Mac | Audio Unit (AUv2) | `Mode3-0.5.0-macOS.pkg` |
| Ableton Live or REAPER on Mac | VST3 or AU | Same Mac installer |
| Ableton Live or REAPER on Windows | VST3 | `Mode3-0.5.0-Windows-x64.zip` |
| REAPER on Linux (experimental) | VST3 | `Mode3-0.5.0-Linux-x86_64.tar.gz` |

Quit your DAW before installing. Keep one copy of each format and use the same format when reopening a project.

- **macOS 11 or newer, Apple silicon and Intel** — Open the installer to install both formats and the standalone app. For a user-only installation or a single format, use `Mode3-0.5.0-macOS-Manual.zip`. The installer is unsigned and the bundles are ad hoc signed. macOS may block them because they have no Apple notarization.
- **Windows 10 or 11, Intel or AMD x64** — Extract the ZIP and copy the entire `Mode3.vst3` folder to `C:\Program Files\Common Files\VST3\`. Keep `Mode3.exe` outside the plug-in folder. This build is unsigned.
- **Linux x86-64 (experimental)** — Extract the archive and copy the entire `Mode3.vst3` folder to `~/.vst3/`. Run `./Mode3` from the extracted directory for standalone use. See the [installation guide](docs/Installation.md) for library requirements.

The [installation guide](docs/Installation.md) covers upgrades, host menus, rescanning, ARA and removal. Each package also includes instructions and license notices.

## Make a loop

1. Add **Mode3** to an audio track. In **HOST TRANSPORT** mode, click **Capture**, play a passage and stop playback. Alternatively, choose **Load audio** or drop a file onto the editor. In the standalone app, start with a file.
2. Drag across the waveform to select a fragment. Start playback again. All three playheads use the same selection.
3. Try tuning one voice down 12 semitones and another up 7, then reverse the third. Mute a voice to hear the others without resetting its position.
4. Open **Effects** to rearrange slices or filter a voice. You can record yourself playing the controls or export a loop with the current settings.

## Record a live performance

Want to save a pitch sweep, a sudden reverse or a perfectly timed **Shuffle**? Record the **output** of the Mode3 track in your DAW. Mode3’s **Capture** records the input, and **Render** uses the settings you had when you clicked it.

1. Get your loop playing, then stop the transport. Create a new stereo audio track for the take.
2. Route the Mode3 track’s processed audio to the new track using an unused bus or a **Post FX** input. Arm only the new track.
3. Press **Record** in your DAW and play the Mode3 controls. Stop, disarm the recording track and listen back with the original track muted.

The new clip contains the sound of your performance. To edit the knob movements later, use plug-in automation. The [live recording guide](docs/Guide.md#record-a-live-performance) covers Logic Pro, Ableton Live and REAPER, plus an automation workflow for GarageBand.

## Get the processed loop back into your project

**Render** saves a stereo WAV with your Mode3 voices and effects. Drag the finished WAV from the bottom of the tab to place it on your timeline.

1. Select **Bars** or **Seconds**, then set **Length**. For an eight-second clip at 120 BPM in 4/4, choose **Bars** and enter **4**. [BPM sets the duration in Bars mode](docs/Guide.md#how-bpm-affects-the-export) while the voices keep their speed.
2. Click the green **Render** button. Wait for **Rendered** beside it. You can use **Preview** to hear the saved WAV.
3. Grab the **Drag rendered audio** box at the bottom left, marked with six dots. Drop it onto a **new audio track** where you want the clip to start.
4. Solo the new track to check the clip. Mute the original Mode3 track if you only want to hear the WAV.

![Render tab after a four-bar export. Drag the outlined box at bottom left, beside Preview, onto a new audio track.](docs/Render.png)

**If the drop fails**, click **Show file** and import the WAV from its folder. **If you see ARA / HOST REGIONS**, use your DAW’s bounce or render command instead. See the [rendering guide](docs/Guide.md#put-a-processed-loop-on-the-timeline) for details.

**Back up the audio with your project.** Sessions store paths to imported and captured files. Captures and renders normally live in your Music folder under `Mode3/Captures` and `Mode3/Renders`. **Clear audio** restores track input and keeps your saved WAVs.

## Documentation

- [User guide](docs/Guide.md) — waveform gestures, tuning, effects, transport, capture, rendering and ARA
- [Build and test](docs/Building.md) — pinned SDKs, platform commands, packaging and source map
- [Release notes](CHANGELOG.md) — feature history and compatibility
- [Roadmap](ROADMAP.md) — Live Record and pitch-preserving time stretching

## License

Copyright © 2026 Will Ashby. Mode3 is licensed under the [GNU Affero General Public License, version 3 only](LICENSE) (`AGPL-3.0-only`). It comes without warranty. See [third-party notices](ThirdPartyNotices/README.md) for JUCE, the ARA SDK and other components.
