#!/usr/bin/env bash
# Package and verify all universal Release bundles without installing them.
set -euo pipefail
if [[ $# -gt 2 || "$(uname -s)" != Darwin ]]; then
    echo 'Usage on macOS: bash scripts/package-macos.sh [build-directory] [output-directory]' >&2
    exit 1
fi
project="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="${1:-$project/build}"
output="${2:-$project/out}"
release="$build/Mode3_artefacts/Release"
version="$(cat "$build/Mode3-version.txt")"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Invalid build version' >&2; exit 1; }
name="Mode3-$version-macOS"
mkdir -p "$output"
output="$(cd "$output" && pwd)"
files=("$name.pkg" "$name-Manual.zip" "$name-INSTALL.txt" "$name-SHA256SUMS.txt")
for file in "${files[@]}"; do
    if [[ -e "$output/$file" ]]; then
        echo "Output exists. Choose another directory for $file." >&2
        exit 1
    fi
done
work="$(mktemp -d "$output/.mode3-package.XXXXXX")"
trap 'rm -rf "$work"' EXIT
payload="$work/root"
manual="$work/manual/$name"
support="$payload/Library/Application Support/Mode3"
mkdir -p "$manual" "$support"

cat > "$work/$name-INSTALL.txt" <<EOF
Mode3 $version for macOS 11 and later
Universal build for Apple silicon and Intel. Check your host's own OS requirements.

Quit all audio apps first. If you already installed Mode3 for your user,
move that copy outside ~/Library/Audio/Plug-Ins before a system install.
Keep one copy of each format. Choose one installation method below.

SYSTEM INSTALL
Open $name.pkg and follow the prompts. An administrator account is
required. Installer upgrades existing copies at these paths.
/Library/Audio/Plug-Ins/Components/Mode3.component
/Library/Audio/Plug-Ins/VST3/Mode3.vst3
/Applications/Mode3.app
/Library/Application Support/Mode3/  (instructions and licenses)

MANUAL INSTALL
Extract $name-Manual.zip. In Finder use Go > Go to Folder and copy the
entire bundles into the folders below. Create missing folders as needed.
Mode3.component  ->  ~/Library/Audio/Plug-Ins/Components/
Mode3.vst3       ->  ~/Library/Audio/Plug-Ins/VST3/
Mode3.app        ->  ~/Applications/  (optional standalone app)
You can install just the format your DAW uses.

The installer is unsigned. The bundles are ad hoc signed and have no
Apple notarization. macOS may block the installer or a bundle. Verify the
download against a trusted checksum before approving a blocked item in
System Settings > Privacy & Security. https://support.apple.com/en-us/102445

LOAD ON AN AUDIO TRACK
Logic Pro          Audio FX > Audio Units > Will Ashby > Mode3
GarageBand         Enable Audio Units in Settings > Audio/MIDI. Open Smart
                   Controls, then Plug-ins > Audio Units > Will Ashby > Mode3.
Ableton Live       In Settings > Plug-Ins enable the VST3 system folders.
                   Find Mode3 in Plug-Ins and drag it to the track.
REAPER             Click FX, search for Mode3 and add the VST3 or AU.
If missing, restart the Mac and rescan in your host's plug-in manager.
In Logic use Reset & Rescan Selection. In REAPER use Preferences > Plug-ins
> VST > Re-scan. Earlier versions may label Settings as Preferences.

FIRST LOOP
In HOST TRANSPORT mode click Capture, play a passage, then stop the DAW.
Play again to hear the loop. Drag on the waveform to select a fragment.
Clear audio resumes normal track input. In standalone mode use Load audio.
The ARA / HOST REGIONS display means the host supplies audio and controls
trims. Choose a regular insert without ARA to use Capture and Render.
Keep imported files and Music/Mode3/Captures and Renders with your projects.
Sessions reference audio by path. Clear audio keeps your saved files.

UNINSTALL
Quit audio apps and remove the installed bundles and instructions listed
above. Keep your audio files. See LICENSE and ThirdPartyNotices for terms.
The matching Mode3 $version source archive includes build instructions.
EOF
cp "$work/$name-INSTALL.txt" "$support/INSTALL.txt"
cp "$project/LICENSE" "$support/"
ditto --norsrc --noextattr --noqtn "$project/ThirdPartyNotices" "$support/ThirdPartyNotices"
ditto --norsrc --noextattr --noqtn "$support" "$manual"

verify_bundle() {
    local bundle="$1" plist="$1/Contents/Info.plist"
    [[ -x "$bundle/Contents/MacOS/Mode3" ]] || { echo "Missing executable in $bundle" >&2; exit 1; }
    [[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$plist")" == "$version" ]]
    [[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$plist")" == com.willashby.mode3 ]]
    local archs
    archs=" $(lipo -archs "$bundle/Contents/MacOS/Mode3") "
    [[ "$archs" == *" arm64 "* && "$archs" == *" x86_64 "* ]] || {
        echo "Expected a universal binary in $bundle, found $archs" >&2
        exit 1
    }
    codesign --verify --strict --deep "$bundle"
}

sources=(AU/Mode3.component VST3/Mode3.vst3 Standalone/Mode3.app)
paths=(Library/Audio/Plug-Ins/Components/Mode3.component Library/Audio/Plug-Ins/VST3/Mode3.vst3 Applications/Mode3.app)
for i in 0 1 2; do
    dest="$payload/${paths[$i]}"
    ditto --norsrc --noextattr --noqtn "$release/${sources[$i]}" "$dest"
    codesign --force --sign - "$dest"
    verify_bundle "$dest"
    ditto --norsrc --noextattr --noqtn "$dest" "$manual/$(basename "$dest")"
done

# Never relocate a component to a development build or a user's copy.
plist="$work/components.plist"
pkgbuild --analyze --root "$payload" "$plist"
for i in 0 1 2; do
    /usr/libexec/PlistBuddy -c "Delete :$i:BundleIsRelocatable" "$plist" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Add :$i:BundleIsRelocatable bool false" "$plist"
    /usr/libexec/PlistBuddy -c "Set :$i:BundleIsVersionChecked true" "$plist"
    /usr/libexec/PlistBuddy -c "Set :$i:BundleOverwriteAction upgrade" "$plist"
done
pkgbuild --root "$payload" --component-plist "$plist" --identifier com.willashby.mode3.pkg \
    --version "$version" --install-location / --ownership recommended "$work/$name.pkg"
ditto -c -k --norsrc --noextattr --keepParent "$manual" "$work/$name-Manual.zip"

pkgutil --expand-full "$work/$name.pkg" "$work/expanded"
ditto -x -k "$work/$name-Manual.zip" "$work/unzipped"
diff -qr "$payload" "$work/expanded/Payload"
diff -qr "$manual" "$work/unzipped/$name"
for path in "${paths[@]}"; do
    verify_bundle "$work/expanded/Payload/$path"
    verify_bundle "$work/unzipped/$name/$(basename "$path")"
done
(cd "$work" && shasum -a 256 "${files[@]:0:3}" > "$name-SHA256SUMS.txt")
for file in "${files[@]}"; do
    mv "$work/$file" "$output/"
done
echo "Verified $output/$name.pkg and manual ZIP. No Developer ID or notarization."
