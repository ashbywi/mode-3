#!/usr/bin/env bash
# Package a Linux x86-64 Release build on the build host or a cross-build host.
set -euo pipefail
if (( $# > 2 )); then
    echo 'Usage: bash scripts/package-linux.sh [build-directory] [output-directory]' >&2
    exit 1
fi
project="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="${1:-$project/build}"
output="${2:-$project/out/linux}"

python3 - "$project" "$build" "$output" <<'PY'
import hashlib
import io
import json
from pathlib import Path
import re
import struct
import sys
import tarfile
import tempfile

project, build, output = map(Path, sys.argv[1:])
version = (build / "Mode3-version.txt").read_text().strip()
if not re.fullmatch(r"\d+\.\d+\.\d+", version):
    sys.exit("Invalid Mode3 build version")
name = f"Mode3-{version}-Linux-x86_64"
archive_name = name + ".tar.gz"
checksum = output / (name + "-SHA256SUMS.txt")
output.mkdir(parents=True, exist_ok=True)
if (output / archive_name).exists() or checksum.exists():
    sys.exit("Output already exists. Choose a new output directory.")

release = build / "Mode3_artefacts" / "Release"
module = "Mode3.vst3/Contents/x86_64-linux/Mode3.so"
metadata = "Mode3.vst3/Contents/Resources/moduleinfo.json"
files = {
    module: (release / "VST3" / module).read_bytes(),
    metadata: (release / "VST3" / metadata).read_bytes(),
    "Mode3": (release / "Standalone" / "Mode3").read_bytes(),
    "LICENSE": (project / "LICENSE").read_bytes(),
}
for item in (module, "Mode3"):
    data = files[item]
    if len(data) < 64 or data[:6] != b"\x7fELF\x02\x01":
        sys.exit(f"Expected a 64-bit little-endian ELF file in {item}")
    kind, machine = struct.unpack_from("<HH", data, 16)
    if machine != 62 or kind not in ((3,) if item == module else (2, 3)):
        sys.exit(f"Unexpected file type or architecture in {item}")
for symbol in (b"GetPluginFactory", b"ModuleEntry", b"ModuleExit"):
    if symbol + b"\0" not in files[module]:
        sys.exit(f"Missing VST3 entry point {symbol!r}")
# VST3 metadata permits trailing commas. Keep the original JUCE file intact.
info = json.loads(re.sub(rb",\s*([}\]])", rb"\1", files[metadata]))
if info["Name"] != "Mode3" or info["Version"] != version:
    sys.exit("VST3 metadata does not match this build")
notices = project / "ThirdPartyNotices"
if not (notices / "README.md").is_file():
    sys.exit("Missing third-party notices")
for path in sorted(notices.rglob("*")):
    if path.is_file() and not path.name.startswith("."):
        files[path.relative_to(project).as_posix()] = path.read_bytes()

files["INSTALL.txt"] = f"""Mode3 {version} for Linux x86-64

REQUIREMENTS
Use a 64-bit Linux VST3 host such as REAPER on Intel or AMD. Mode3 uses
X11 (or XWayland), ALSA, FreeType, Fontconfig, glibc and libstdc++.
If your distribution has older libraries, build from the source release.

INSTALL IN REAPER
1. Quit REAPER. Extract this archive and open the extracted folder.
2. Copy the entire Mode3.vst3 folder into ~/.vst3/ in your home directory.
   Create ~/.vst3/ if needed. Move any previous Mode3.vst3 elsewhere first.
   From a terminal in the extracted folder you can run these commands.
       mkdir -p "$HOME/.vst3"
       test ! -e "$HOME/.vst3/Mode3.vst3" && cp -R Mode3.vst3 "$HOME/.vst3/"
3. Reopen REAPER and search for Mode3 in the FX browser on an audio track.
   If missing, check the VST paths in Preferences and rescan. To diagnose
   missing libraries for a trusted build, run the following command.
       ldd "$HOME/.vst3/{module}"

FIRST USE
Choose Load audio and start playback, or capture audio from a track by
clicking Capture before playback and Stop capture at the end of the pass.
If ARA supplies host regions, use a regular insert for the capture workflow.
Keep imported and captured audio with your project. Mode3 links to files
by path. Clear audio unloads the source and preserves the saved files.

STANDALONE AND REMOVAL
Run ./Mode3 from the extracted folder to use the standalone application.
To uninstall the plug-in, quit the host and remove ~/.vst3/Mode3.vst3.
The standalone executable and your saved audio are separate.
""".encode()

with tempfile.TemporaryDirectory(dir=output) as staging:
    archive = Path(staging) / archive_name
    with tarfile.open(archive, "w:gz") as package:
        for relative, data in sorted(files.items()):
            member = tarfile.TarInfo(f"{name}/{relative}")
            member.mode = 0o755 if relative in (module, "Mode3") else 0o644
            member.size = len(data)
            package.addfile(member, io.BytesIO(data))

    with tarfile.open(archive, "r:gz") as package:
        for relative, data in files.items():
            if package.extractfile(f"{name}/{relative}").read() != data:
                sys.exit(f"Archive verification failed for {relative}")
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    archive.rename(output / archive_name)
    checksum.write_text(f"{digest}  {archive_name}\n")
print(f"Created and verified {output / archive_name}")
PY
