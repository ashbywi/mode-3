# Building and testing Mode3

Use Git, CMake 3.22 or newer and a C++17 compiler. The bootstrap scripts fetch [JUCE 8.0.14](https://github.com/juce-framework/JUCE/tree/8.0.14) and [ARA SDK 2.3.0](https://github.com/Celemony/ARA_SDK/tree/releases/2.3.0), including its submodules, into the ignored `Dependencies/` directory. The [notices](../ThirdPartyNotices/README.md) list exact revisions. You can set `JUCE_PATH` and `ARA_SDK_PATH` to existing checkouts to build offline.

Run the commands below from the repository root. The default build leaves installed plug-ins alone. The packaging scripts refuse to overwrite existing releases. Choose a fresh output directory when rebuilding a version.

## macOS

Install Xcode and its command-line tools. The default build targets macOS 11 and generates Apple silicon and Intel slices.

```sh
bash scripts/bootstrap.sh
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
bash scripts/package-macos.sh build out
```

Find the AU, VST3 and app under `build/Mode3_artefacts/Release/`. Launch the app with `open build/Mode3_artefacts/Release/Standalone/Mode3.app`. For an Xcode project use `BUILD_DIR=build-xcode bash scripts/bootstrap.sh -G Xcode` and substitute that build directory in subsequent commands.

The package script checks the version, identifier and both architectures, ad hoc signs the staged bundles and verifies their signatures after extracting the installer and ZIP. It writes the installer, manual ZIP, instructions and checksums to `out/`. A notarized distribution needs separate [Developer ID signing and notarization](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution).

For an explicit AU-only development installation, `bash scripts/install-au.sh` copies to the current user's Components folder and refuses to overwrite a prior copy. The command `auval -v aufx Md03 WAsh` validates the **registered** AU. The bundle tests instead load specific build outputs directly in isolated processes without installing them.

## Windows x64

Install Visual Studio 2022 with **Desktop development with C++**, Git and CMake. Run in PowerShell.

```powershell
./scripts/bootstrap-windows.ps1
cmake --build build-windows --config Release --parallel 4
ctest --test-dir build-windows -C Release --output-on-failure
./scripts/package-windows.ps1
```

The default target uses a static MSVC runtime. The script checks both PE binaries and their versions, verifies extracted hashes, and writes the VST3 and standalone ZIP and checksum to `out/windows/`. Use `-BuildDirectory` and `-OutputDirectory` to change packaging paths.

## Linux x86-64

On Ubuntu 24.04 or Debian 12, install the development libraries for the desktop build.

```sh
sudo apt-get update
sudo apt-get install -y build-essential git cmake pkg-config python3 xvfb xauth \
  libasound2-dev libfontconfig1-dev libfreetype6-dev libx11-dev \
  libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev \
  libxrandr-dev libxrender-dev libgl1-mesa-dev

CMAKE_BUILD_PARALLEL_LEVEL=2 bash scripts/bootstrap.sh
cmake --build build --config Release --parallel 2
xvfb-run -a ctest --test-dir build -C Release --output-on-failure
bash scripts/package-linux.sh build out/linux
```

Use `ctest` directly in a graphical session. The packaging script checks the ELF architecture, VST3 entry points and manifest, then verifies the contents of the tarball. A local build will depend on the versions of glibc and libstdc++ in your build environment. The WAV writer uses Linux `renameat2` with `RENAME_NOREPLACE` for atomic publication.

## Portable DSP tests

Only a C++17 toolchain and CMake are needed for the engine and filter tests.

```sh
cmake -S . -B build-dsp -DMODE3_BUILD_PLUGIN=OFF
cmake --build build-dsp --config Release
ctest --test-dir build-dsp -C Release --output-on-failure
```

## Full tests and release checks

The six core suites exercise the loop engine, filter, processor and editor, render, capture and ARA. They cover fractional playback, source trims, rate conversion, deterministic scrambles, smoothing, automation, session recall, transport changes, file limits, cancellation and WAV sample integrity. The in-memory ARA host checks separate editor and renderer instances, region overlaps, document archives, cache invalidation and source access revocation.

On Mac, four suites repeat in VST3 mode alongside the AU runs. Two additional tests load the actual AU and VST3 binaries, initialize them and check stereo pass-through. The AU test needs access to the system Audio Component API. To inspect editor states at several sizes, run this on macOS or Linux.

```sh
build/mode3_plugin_tests "$PWD/build/snapshots/Mode3.png" --ui-matrix
```

The [workflow](../.github/workflows/build.yml) runs native builds and tests on three operating systems and uploads packages as workflow artifacts. It runs on main, version tags, pull requests and manual dispatch. Releases should include the matching source, license notices, installation instructions and checksums alongside each binary package.

Before distributing a build, check it in each target host. Verify scanning, playback, Capture, Clear audio, voice automation, project save and restore, Render, drag-out and removal. In an ARA project, also check trims, mute all voices to confirm live edits reach the renderer, and try a host bounce. Record the host, OS, plug-in format and sample rate with any failure.

## Source map

| Files | Responsibility |
| --- | --- |
| `Source/Dsp/LoopEngine.*` | Three fractional playheads, wrapping, rate conversion, seeded slice jumps and crossfades, mono pan, stereo balance and smoothing |
| `Source/Dsp/ToneFilter.*` | Stereo state-variable filters, logarithmic cutoff, resonance, compensated drive and bypass |
| `Source/PluginProcessor.*` | Wrapper integration, transport, asynchronous loading, automation and state |
| `Source/PluginEditor.*`, `Source/RenderPanel.*` | Native JUCE drawing, waveform, playheads, gestures, preview and file drag-out |
| `Source/AudioCapture.*`, `Source/AudioFileWriter.*` | Bounded recording, worker-thread WAV output and exclusive file publication |
| `Source/OfflineRender.*` | Immutable render snapshots, background processing and boundary crossfade |
| `Source/ARAIntegration.*`, `Source/ARAParameterBridge.*` | ARA document lifecycle, source cache, region rendering, shared settings and host notifications |
| `Tests/` | Regression suites, Mac bundle checks and UI snapshots |

PCM enters ARA through `juce::ARAAudioSourceReader`. The content reader serves host analysis requests. See [JUCE's ARA setup](https://github.com/juce-framework/JUCE/blob/8.0.14/docs/ARA.md). The required ARA information URL defaults to the Mode3 project address in CMake. Set `-DMODE3_WEBSITE=https://example.org/your-project` when distributing a fork. Keep existing IDs stable for updates and choose unique IDs for a separate product.
