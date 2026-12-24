# Installing Mode3

Use the release package for your operating system. The source archive is for building the software. Your host may require a newer OS than the plug-in itself.

Quit audio applications and move any previous copy outside the folders your host scans. Keep a backup until existing sessions reopen successfully. Use only one installation method per format.

## Mac

See [Apple's Audio Unit folder guide](https://support.apple.com/en-us/102239) for standard install locations. The universal installer targets macOS 11 or later on Apple silicon and Intel. Double-click the `.pkg` and follow Installer. This requires administrator access. Alternatively, unzip the manual package, use **Go → Go to Folder** in Finder, and copy the bundles you need to their user folders. Create missing folders as needed.

| Bundle | Installer destination | Manual destination |
| --- | --- | --- |
| `Mode3.component` | `/Library/Audio/Plug-Ins/Components/` | `~/Library/Audio/Plug-Ins/Components/` |
| `Mode3.vst3` | `/Library/Audio/Plug-Ins/VST3/` | `~/Library/Audio/Plug-Ins/VST3/` |
| `Mode3.app` | `/Applications/` | `~/Applications/` |

The installer also writes the instructions and licenses to `/Library/Application Support/Mode3/`. A system install leaves user copies in place. Move older user copies aside to avoid scanning the wrong version.

The bundles have ad hoc signatures. The package has no Developer ID signature or Apple notarization. If macOS blocks a trusted download, verify the checksum and follow [Apple's instructions for opening software](https://support.apple.com/en-us/102445). Avoid disabling system security settings.

## Windows

Use the Windows x64 ZIP with a 64-bit VST3 host on Windows 10 or 11. Extract it first, then copy **the whole** `Mode3.vst3` folder to `C:\Program Files\Common Files\VST3\`. Leave its `Contents` directory intact. The system folder may require administrator permission. In REAPER, you can instead put the bundle in a user-owned folder and add its parent to the VST scan paths. Run `Mode3.exe` directly for standalone use.

## Linux (experimental)

Test this build on a copy of your project. The x86-64 archive targets Intel and AMD Linux. The 0.5.0 binary uses glibc 2.35 or newer, libstdc++ with GLIBCXX_3.4.30, X11 or XWayland, ALSA, Fontconfig and FreeType. For older distributions, [build locally](Building.md).

Extract the tarball. From the extracted folder, copy the VST3 bundle without replacing an existing version.

```sh
mkdir -p "$HOME/.vst3"
test ! -e "$HOME/.vst3/Mode3.vst3" && cp -R Mode3.vst3 "$HOME/.vst3/"
```

Use `./Mode3` for the standalone app. If the host skips the plug-in, check for missing libraries in your installed copy with `ldd ~/.vst3/Mode3.vst3/Contents/x86_64-linux/Mode3.so`.

## Find Mode3 on an audio track

| Host | Where to look |
| --- | --- |
| Logic Pro | Choose **Audio FX → Audio Units → Will Ashby → Mode3**. If missing, select Mode3 in **Settings → Plug-in Manager** and use **Reset & Rescan Selection**. |
| GarageBand | Enable Audio Units under **Settings → Audio/MIDI**, then open **Smart Controls → Plug-ins → Audio Units → Will Ashby → Mode3**. |
| Ableton Live | In **Settings → Plug-Ins**, enable the VST3 system folders and rescan. Drag Mode3 from the Plug-Ins browser to a track. AU is also available on Mac. Use VST3 for a Set shared across Mac and Windows. See the [Mac](https://help.ableton.com/hc/en-us/articles/209068929-Using-AU-and-VST-plug-ins-on-macOS) and [Windows](https://help.ableton.com/hc/en-us/articles/209071729-Using-VST-plug-ins-on-Windows) instructions. |
| REAPER | Click **FX**, search for **Mode3**, and choose VST3 or, on Mac, AU. Check **Preferences → Plug-ins → VST** for scan paths and **Re-scan**. See the [REAPER guide](https://dlx.reaper.fm/userguide/html/). |

Older hosts may call Settings **Preferences**. If the AU is missing, restart the Mac after installation. On a Mac with one installed copy, run `auval -v aufx Md03 WAsh` in Terminal to check that registered component.

## If Capture is unavailable

**ARA / HOST REGIONS** means the host supplies the audio. Use a regular insert for **Capture**, **Load audio** and **Render**. In REAPER, if needed, disable **Enable ARA for plug-ins that support it** under **Preferences → Plug-ins → ARA**, restart, and add a new instance in a separate project. Restore that preference before opening projects that rely on ARA. The standalone app opens files and has no track input.

## Remove Mode3

Quit the host. Remove the installed bundles and optional standalone app from the paths above. On macOS the installer documentation can also be removed from `/Library/Application Support/Mode3/`. Keep imported audio, captures and renders if any projects depend on them.
