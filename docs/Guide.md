# Mode3 user guide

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

## Render and drag a WAV

1. In file or capture mode, select the fragment and set the voices and effects. Open **Render**.
2. Choose **Seconds** or **Bars**. Bars use host tempo and meter when supplied, otherwise use the displayed manual settings. These values are fixed when rendering begins.
3. Optionally enable **Boundary crossfade** for 1–200 ms, initially 10 ms. Choose **Save folder…** or keep **Music → Mode3 → Renders**.
4. Click **Render**. The worker writes a unique stereo 32-bit floating-point WAV at the active sample rate. It starts at the fragment's beginning with a snapshot of the voices, effects, output and loop fade. Changes during export, including DAW automation and tempo moves, have no effect on this WAV.
5. Click **Preview** to hear the saved result once, then drag **Drag rendered audio** onto a DAW track. **Show file** opens its folder for manual import. The original render stays in place.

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
