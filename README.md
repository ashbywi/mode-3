# Mode3

Mode3 is a three-voice varispeed looper for macOS, Windows and Linux. Capture a passage from an audio track or open a file, select a loop, then play it back at three independent speeds. Each voice has its own pitch, direction, level, pan, mute, Scrambler and filter.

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
4. Open **Effects** to rearrange slices or filter a voice. In **Render**, choose a length, save a stereo WAV and drag it into your DAW.
5. Choose **Clear audio** to restore track input. The recorded WAV and your voice settings stay intact.

**Back up the audio with your project.** Sessions store paths to imported and captured files. Captures and renders normally live in your Music folder under `Mode3/Captures` and `Mode3/Renders`.

## Documentation

- [User guide](docs/Guide.md) — waveform gestures, tuning, effects, transport, capture, rendering and ARA
- [Build and test](docs/Building.md) — pinned SDKs, platform commands, packaging and source map
- [Release notes](CHANGELOG.md) — feature history and compatibility

## License

Copyright © 2026 Will Ashby. Mode3 is licensed under the [GNU Affero General Public License, version 3 only](LICENSE) (`AGPL-3.0-only`). It comes without warranty. See [third-party notices](ThirdPartyNotices/README.md) for JUCE, the ARA SDK and other components.
