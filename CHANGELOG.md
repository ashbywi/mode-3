# Mode3 release notes

## 0.5.0

- **Clear audio** unloads a loop and returns an ordinary insert to track input while preserving settings and saved files.
- VST3 and standalone builds for Windows x64 and Linux x86-64. The universal Mac package includes AU, VST3 and standalone formats.
- Capture and Render publish WAV files without replacing an existing file on any supported platform.
- Added automated tests for both Mac wrapper modes and direct loading of the Mac bundles. Updated build scripts, dependencies, packaging and documentation for distribution.

The AU identifiers, parameter IDs and ARA archive identity are retained for existing projects. Continue to use a project's original plug-in format.

## Earlier versions

| Version | Change |
| --- | --- |
| 0.4.1 | Updated editor lettering and colors. |
| 0.4.0 | Added capture from an ordinary audio track, permanent WAV storage and session recall. |
| 0.3.0 | Added a shared waveform selection, zoom, offline render, boundary crossfade, preview and drag-out. |
| 0.2.1 | Fixed shared control updates and audio refresh across separate ARA editor and playback instances. |
| 0.2.0 | Added local and linked Scramblers and independent filters. |
| 0.1.3 | Added continuous pitch knobs, detents and per-voice Semitone mode. |
| 0.1.2 | Expanded the tuning range with ±14 and ±21 semitones. |
| 0.1.1 | Three independent playback voices with automatable mutes that preserve level and phase, AU and standalone operation, and ARA region playback. |
