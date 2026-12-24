# Mode3 user guide

Already have a loop you like? [Record yourself playing the controls](#record-a-live-performance) or [render a WAV with the current settings](#put-a-processed-loop-on-the-timeline).

## Choose your source

| Editor status | Source | Playback |
| --- | --- | --- |
| HOST TRANSPORT | Open a file or capture the input of an ordinary AU or VST3 insert | Starts and stops with the DAW |
| Standalone | Open or drop a file, then select an audio output device if needed | Use **Play** and **Stop** |
| ARA / HOST REGIONS | The host assigns audio regions and controls their start and trim | Follows the regions on the timeline |

An ordinary insert passes through incoming audio until you load a source. The loop then replaces the input and follows the project clock, with phase anchored at timeline time zero. Changing the selection preserves this alignment. Moving an audio region in the DAW leaves the internal loop in place. Standalone playback begins at the start of the selection, or at its last sample for a reversed voice. Applying a new selection restarts standalone preview.

## Capture a passage

1. Insert Mode3 on the audio track. Effects placed before Mode3 are included in the capture. Later inserts process the output.
2. Position the DAW playhead and click **Capture**. **Waiting...** means recording will start with transport. If transport is already running, recording begins as soon as preparation finishes.
3. Play the passage. The track passes through while Mode3 temporarily suspends the prior loop and render preview.
4. Stop the DAW or click **Stop capture**. Wait for **Saving...** to finish before saving your project. The entire take becomes the shared loop. Voice and effect settings stay intact.
5. Play the project again to hear the loop. Select a shorter fragment if desired.

**Cancel capture** keeps the previous source. Closing the editor leaves recording active. A seek or cycle wrap ends the contiguous take. Loading a session or changing the device format cancels an unfinished capture. The limit is **300 seconds or 256 MiB** of decoded audio, whichever comes first. Capture needs mono or stereo input and real-time transport.

Every successful take gets its own 32-bit floating-point WAV under **Music → Mode3 → Captures**. A failed save preserves the previous source. **Clear audio** stops pending capture, file loading and preview, clears the waveform and restores track input or stops standalone playback. It preserves all saved files and voice settings. Host-owned ARA sources can only be managed by the host.

## Select and navigate

All three voices read the same fragment. The editor highlights the selected audio and shows its start, end and duration in seconds. Numbered playheads and the three time readouts identify each voice even at overlapping positions.

| Gesture | Result |
| --- | --- |
| Drag on the waveform | Select a fragment |
| Drag either edge | Resize the selection |
| Drag inside | Move it while keeping the duration |
| Shift-drag | Draw a new selection anywhere |
| Escape during a drag | Cancel the change |
| **Zoom** or **Full view** | Magnify the selection or show the entire file |
| **Reset selection** | Use the whole source |

Release to apply a drag. A click alone leaves the selection unchanged. Boundaries align to source samples and survive session recall. Loading a new file restores the full range. Editing never modifies the source file. The default editor is 1060 × 840, resizable from 900 × 760 to 1500 × 1200.

## Tune and mix the voices

Change **Pitch / Speed** independently for each voice from −24 to +24 semitones. Transposition changes playback speed. An octave up doubles the rate, an octave down halves it. **Reverse** changes direction. A muted head continues to advance at its saved level and pitch so it comes back in phase.

- Drag vertically or enter a value. Double-click to reset to zero.
- Detents mark −24, −19, −12, −7, 0, +7, +12, +19 and +24. Shift-drag for finer movement without detents.
- Arrow keys move by 0.1 semitone, or 0.01 with Shift. **Semitone** switches to one-semitone steps. Disable it to recover prior fine tuning unless you adjusted the pitch in that mode.
- All voices transpose the original source. Try +7 for one equal-tempered fifth, +14 for two and +21 for three.
- Adjust each voice's level and pan. Watch the sum at **Output**. There is no limiter, and overlapping regions, resonance or high voice levels can exceed full scale.

Host automation covers the controls, including mute and tuning modes. Ordinary inserts read parameters each audio block. ARA applies edits to the assigned audio modifications.

## Scrambler and filter

![Effects panel with local Scramblers and filters for three voices](Effects.png)

**Scrambler** divides the selection into 2, 4, 8, 16 or 32 equal slices. The jump interval uses the loop duration at normal speed, independent of project tempo, voice pitch and direction. In ARA the clock uses the assigned region's source trim. Fast voices can play beyond a slice before the next jump. Short crossfades soften transitions.

**Pattern** repeats the sequence each loop. **Evolve** changes it reproducibly. **Shuffle** selects another saved seed. **Mix** blends scrambled and ordinary playback. The original timeline continues underneath, so bypass returns to its current phase.

**Link all voices** temporarily overrides local grids, patterns and mixes. The voices jump together and continue at their own speeds and directions. Unlinking restores the local settings. Each ARA region keeps its own origin and loop length.

**Filter** always stays independent per voice. Turn left for low-pass and right for high-pass. Double-click for neutral. Resonance emphasizes the cutoff and Drive adds compensated soft saturation. Center and bypass become fully dry after a short ramp.

## Record a live performance

Use your DAW to record the sound coming **out of** Mode3 while you play the controls. For example, start with one voice, bring in a reversed second voice, then press **Shuffle** and sweep the filter. The recording keeps the timing of those moves even if you change the plug-in settings later.

| What you want to keep | What to use |
| --- | --- |
| The incoming passage to use as a loop | Mode3 **Capture** |
| A WAV of a chosen length with the current settings | Mode3 **Render** |
| The audio you perform in real time | Your DAW’s **Record** button and a second audio track |
| Control movements you can revise later | Your DAW’s plug-in automation |

### Set up two tracks

Call the track with Mode3 **Loop** and create an empty stereo audio track called **Take**. Leave Mode3 on Loop only. Stop any render preview, play the project and check that you hear the live loop. Stop playback before setting up the route.

**Loop → Mode3 → bus or post-effects output → Take**

Use one listening path so the loop doesn’t sound twice as loud. Keep Take’s output separate from the bus feeding its input to avoid feedback. If you only want Mode3 in the recording, bypass any later inserts on Loop.

#### Logic Pro

1. On **Take**, choose an unused stereo bus in the **Input** slot, for example **Bus 10**.
2. On **Loop**, note the current **Output** and change it to that same bus. Leave Take’s output on **Stereo Out**. If Logic creates an extra Aux for this bus, set that Aux to **No Output** so you only hear Take.
3. Enable input monitoring **I** and record-enable **R** on Take. Press **Record** in Logic and perform. After stopping, turn off **I** and **R**, restore Loop’s original output and mute Loop to check the take.

See [Logic Pro channel strip controls](https://support.apple.com/guide/logicpro/channel-strip-controls-lgcpbc219210/mac).

#### Ableton Live

1. In Arrangement View, set **Take → Audio From** to **Loop**. In the chooser below it, select **Post FX**. Choose **Post Mixer** if you also want Loop’s track fader and pan changes.
2. Set **Monitor** on Take to **Off** so you hear Loop directly. Arm only Take and start **Arrangement Record**.
3. Play the controls, stop recording, disarm Take and deactivate Loop to hear the recorded clip by itself.

See [Live’s routing and monitoring guide](https://www.ableton.com/en/live-manual/12/routing-and-i-o/).

#### REAPER

1. Drag **ROUTE** from **Loop** to **Take** to create a stereo send. Use **Post-Fader (Post-Pan)**. Disable **Master/parent send** on Loop so you hear it only through Take.
2. On Take, select **Input → None** to exclude hardware inputs. Right-click its record-arm button and choose **Record: output → Stereo**. Enable monitoring and arm Take.
3. Press **Record** in REAPER and perform. Stop and save the take. Disarm Take, mute the send and restore Loop’s **Master/parent send**. Mute Loop to audition the recording.

See the [REAPER User Guide](https://dlx.reaper.fm/userguide/html/) sections on sends and recording track output.

#### GarageBand on Mac

For an editable alternative, press **A** to show automation. Choose an available Mode3 parameter from the track’s automation menu and draw the changes. Solo the track, use **Share → Export Song to Disk**, then drag the exported file onto a new audio track. This workflow plays back the automation you drew. It won’t capture spontaneous knob moves during export.

See Apple’s guides to [track automation](https://support.apple.com/guide/garageband/show-track-automation-curves-gbnd939b92d8/mac) and [exporting a song](https://support.apple.com/guide/garageband/export-songs-to-disk-or-icloud-gbnd7cbf5ed9/mac).

### Check the routing with a short take

Record a few seconds and mute all three voices halfway through. Play back Take alone. You should hear the loop fall silent where you muted it. If the original passage plays straight through, check that the recording receives the signal **after** Mode3 and that **Capture** and **Preview** are off.

## Put a processed loop on the timeline

Use **Render** after capturing a passage or loading a file. Mode3 combines the audible voices and effects into one stereo WAV. You decide where to place the clip in your project. If the editor says **ARA / HOST REGIONS**, use the [host’s bounce or render command](#ara-and-logic-pro).

### Example — place a four-bar loop at bar 9

1. Create an empty **audio track** with no Mode3 insert. Keep the original track so you can edit the loop later.
2. In Mode3, open the **Render** tab beside **Effects**. Choose **Bars**, then enter **4** for **Length**. Check the tempo and time signature. At 120 BPM in 4/4 the WAV will last eight seconds, even if the selected fragment is shorter.
3. Click the green **Render** button below the save folder. Wait for **Rendered** beside the button. The box at the bottom can still show the previous file while the next render is in progress. **Preview** is optional.
4. Press and hold anywhere in the **Drag rendered audio** box, next to the six dots. Keep holding the mouse as you move out of the plug-in window. Release over **bar 9** on the new audio track.
5. Solo that track and play from bar 9. Once you hear the new clip, mute the original Mode3 track to avoid hearing the loop twice. Keep the WAV with your project files.

![The completed render appears in the wide outlined box to the left of Preview. Drag that box to a new audio track.](Render.png)

### If the clip is missing or sounds different

| What happened | What to do |
| --- | --- |
| The DAW ignored the drop, or the editor covers the timeline | Click **Show file**. Drag the WAV from its folder or use your DAW’s audio import command. Choose the file from **Renders** for the processed version. **Captures** holds the original input. |
| The old loop plays over the imported clip | Move the clip to a fresh audio track and solo it. While a loop is loaded, Mode3 replaces the audio coming into its track. |
| The WAV still has my earlier settings | Click **Render** again after changing the sound, wait for completion, then drag the new file. Earlier clips stay unchanged. |
| Render is unavailable | Finish or cancel any capture, wait for audio to load, and check the duration. In ARA mode, bounce the region in the host. |

### How BPM affects the export

**Bars** converts the requested bar count into a file duration. The voices keep playing at the speeds you set. A short fragment can repeat several times, and the WAV can end partway through a repetition. Mode3 does not stretch the source to fit the beat.

| Length | BPM | Meter | WAV duration |
| --- | ---: | --- | ---: |
| 4 bars | 120 | 4/4 | 8.000 s |
| 4 bars | 90 | 4/4 | 10.667 s |
| 4 bars | 60 | 4/4 | 16.000 s |
| 4 bars | 140 | 7/8 | 6.000 s |

- **Host timing** means the DAW supplies both tempo and time signature. The fields are locked. If the display hasn’t caught up with a project change, start playback briefly so the host can send the updated values.
- **Manual timing** lets you enter BPM and meter in **Bars** mode. This applies in the standalone app and when either host value is missing.
- **Seconds** always uses a fixed duration and disables the tempo controls. Choose the unit before setting the length because switching units resets the value.

Check the duration at the top right of the panel. Mode3 uses the tempo and meter at the moment you click **Render**. For a passage that follows a changing tempo map, use your DAW’s bounce or record function.

### What the WAV includes

Each render saves a new stereo 32-bit floating-point WAV at the active sample rate. Playback starts at the beginning of the selection, independent of the DAW playhead. The file includes the current voices, effects, output and loop fade. To keep moving controls, DAW automation or effects after Mode3, [record a live performance](#record-a-live-performance) or bounce the track through your DAW.

**Save folder…** changes the destination for future renders. The default is **Music → Mode3 → Renders**.

If you plan to repeat the clip, try **Boundary crossfade** at 10 ms and adjust it between 1 and 200 ms.

**Loop fade** applies a 0–20 ms fade to silence at playback boundaries, which can create a small dip. **Boundary crossfade** instead blends an extra continuation into the opening of the finished file with complementary cosine weights. This preserves frame count and duration. On very short exports the blend is limited to half the file. It may soften the opening transient. Independently pitched voices can still have different end phases.

Preview plays the saved result without applying live effects again. If the host suspends a stopped track, start transport. Stop preview before a real-time bounce. Offline host processing automatically excludes preview. Closing the editor or releasing the audio device stops preview.

Renders are limited to **0.1–300 seconds** and **256 MiB** of decoded stereo audio including the continuation. Canceling a new render leaves earlier files intact. The last path, options and destination are saved with the session. Missing files are reported on preview or drag.

## ARA and Logic Pro

For ordinary capture and file playback on Apple silicon, use the native AU. For third-party ARA, [Apple describes running Logic under Rosetta](https://support.apple.com/en-us/102082). Check that your Logic and macOS versions offer this option. The regular plug-in workflow is available without ARA.

Place Mode3 first in the audio track's Audio FX slots, then start playback to establish communication. Look for **ARA / HOST REGIONS**. The host supplies audio and region trims. Only assigned regions play, and overlapping regions sum. Use the host's rendering workflow, such as **Bounce in Place** in Logic. Keep the original region while checking the result.

Separate editor and playback instances share settings through the audio modification. A view-only editor follows the host selection. Regions sharing a modification also share sound edits. Distinct modifications stay independent. Manual control edits publish immediately on the control thread. Audio-thread changes are combined at up to 60 Hz, so ARA automation has no sample-accurate timing.

## Project portability and limits

- Store original files, capture WAVs and rendered clips with your project. Mode3 remembers absolute paths. Reload missing sources after a move. Old sessions that reference the original demo restore it automatically.
- Only mono and stereo sources are supported. The decoded limit is 256 MiB per source. ARA caches a whole source even for a short trim. The host retains the original audio, and the ARA archive saves settings.
- ARA support covers region playback and settings. Custom analysis, time stretching, per-region presets and editor preview rendering are unavailable.
- Playback uses linear interpolation. Fast playback can alias, drive has no oversampling, and abrupt automation or seeks can click. A seek or source change resets filter history. Seeded patterns with fixed controls are repeatable. A seek cannot reconstruct prior pitch automation or filter ringing.
