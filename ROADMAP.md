# Mode3 roadmap

These are ideas for future versions. Neither feature has a release date. The [user guide](docs/Guide.md) covers what you can do today.

## Live Record

**Goal** — Record a performance inside Mode3 without setting up a bus or a second recording track. Start a take, sweep the pitch, reverse a voice, shuffle slices and move the filter. Keep the resulting audio with the timing of every move intact.

### Proposed workflow

1. Load or capture a loop. Press **Live Record** to start recording Mode3’s stereo output. If the DAW is stopped, arm the take and start with transport.
2. Play the controls while the loop repeats. Show elapsed time and keep recording across loop boundaries.
3. Press **Stop** or stop transport. Save a new WAV, then reuse the Render tab’s **Preview**, **Show file** and drag-to-track controls. Keep the original loop and settings available for another take.

Record the signal after Mode3’s voices, effects and output level, before any later DAW inserts. Keep **Capture** for incoming audio and **Render** for a fixed snapshot. Use DAW automation when you want to edit the gestures afterward.

**First test** — Record several repeats, mute all voices for one pass, then bring them back in reverse. The saved take should reproduce that silence and return at the right moments. A canceled take must leave earlier recordings intact.

**Available today** — [Record the processed output onto another track in your DAW](docs/Guide.md#record-a-live-performance).

## Pitch-preserving time stretching

**Goal** — Slow down or speed up the loop while keeping each voice at its chosen pitch.

### What stays in sync

Today the voices share a selection and follow the same transport clock. Each playhead wraps independently. Raising a voice by an octave doubles its playback speed, so it completes two passes while an unshifted voice completes one. Linked Scramblers jump together, then the voices continue at their own rates.

### First experiment — one speed control for all three voices

Stretch the selected audio once, then let the three voices read that shared result using their existing pitch and direction settings. Keep **1×** as the default so existing projects sound the same. Derive the Scrambler grid from the stretched loop’s duration.

For a four-second selection with fixed pitches and Scrambler off, each cell shows the time for one pass.

| Shared speed | Voice at −12 semitones | Voice at 0 | Voice at +12 semitones |
| --- | ---: | ---: | ---: |
| ½× | 16 s | 8 s | 4 s |
| 1× (current behavior) | 8 s | 4 s | 2 s |
| 2× | 4 s | 2 s | 1 s |

At half speed, every pass takes twice as long. The voices still complete one, two and four passes respectively before meeting again. Other intervals, such as a fifth, can produce overlapping patterns without a common short repeat.

**First test** — Compare the same selection at all three speeds. Check pitch, stereo alignment, clear attacks and smooth loop joins. Verify that a transport seek lands at the expected positions, linked Scrambler jumps stay together and Render matches playback from the same starting point.

### Questions to explore

- **Changing speed during playback.** Start with a fixed speed per take. Compare immediate changes with switching at the next shared loop boundary. Listen for clicks, gaps and drift.
- **Fitting a phrase to bars.** Could the shared control stretch a selection to exactly two or four bars at the project tempo? Today [Render’s BPM setting](docs/Guide.md#how-bpm-affects-the-export) sets only the length of the exported file.
- **All voices restarting together.** If every voice should finish on the same beat even at different pitches, try an optional mode with one common cycle length and independent pitch shifting. Keep the current varispeed behavior available for evolving patterns.
