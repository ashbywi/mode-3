# Package an existing Windows x64 Release build. This script never installs it.
[CmdletBinding()]
param(
    [string]$BuildDirectory = "",
    [string]$OutputDirectory = ""
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest
if ($env:OS -ne "Windows_NT") { throw "Run this script on Windows." }
$projectDirectory = Split-Path -Parent $PSScriptRoot
if (-not $BuildDirectory) { $BuildDirectory = Join-Path $projectDirectory "build-windows" }
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $projectDirectory "out/windows" }
$BuildDirectory = [System.IO.Path]::GetFullPath($BuildDirectory)
$OutputDirectory = [System.IO.Path]::GetFullPath($OutputDirectory)
$bundle = Join-Path $BuildDirectory "Mode3_artefacts/Release/VST3/Mode3.vst3"
$binary = Join-Path $bundle "Contents/x86_64-win/Mode3.vst3"
$standalone = Join-Path $BuildDirectory "Mode3_artefacts/Release/Standalone/Mode3.exe"
$manifest = Join-Path $bundle "Contents/Resources/moduleinfo.json"
foreach ($path in @($binary, $standalone, $manifest)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Build the Windows x64 Release VST3 and standalone targets first. Missing $path"
    }
}
$version = (Get-Content -LiteralPath (Join-Path $BuildDirectory "Mode3-version.txt") -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "Invalid build version: $version" }
function Assert-ReleaseBinary([string]$Path, [string]$ExpectedVersion) {
    $binaryVersion = (Get-Item -LiteralPath $Path).VersionInfo.ProductVersion
    if ($binaryVersion -ne $ExpectedVersion) {
        throw "Version $binaryVersion in $Path differs from $ExpectedVersion. Rebuild first."
    }

    # Verify the PE signature and machine type without external tools.
    $reader = [System.IO.BinaryReader]::new([System.IO.File]::OpenRead($Path))
    try {
        if ($reader.ReadUInt16() -ne 0x5a4d) { throw "Invalid Windows binary at $Path" }
        $reader.BaseStream.Position = 0x3c
        $peOffset = $reader.ReadUInt32()
        $reader.BaseStream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550 -or $reader.ReadUInt16() -ne 0x8664) {
            throw "Expected a Windows x64 binary at $Path"
        }
    } finally {
        $reader.Dispose()
    }
}

Assert-ReleaseBinary $binary $version
Assert-ReleaseBinary $standalone $version

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$artifactName = "Mode3-$version-Windows-x64"
$zipPath = Join-Path $OutputDirectory "$artifactName.zip"
$checksumPath = Join-Path $OutputDirectory "$artifactName-SHA256SUMS.txt"
foreach ($path in @($zipPath, $checksumPath)) {
    if (Test-Path -LiteralPath $path) { throw "Output already exists; choose another folder: $path" }
}
$staging = Join-Path $OutputDirectory (".mode3-package-" + [guid]::NewGuid().ToString("N"))
$payload = Join-Path $staging $artifactName
New-Item -ItemType Directory -Path $payload -Force | Out-Null
try {
    Copy-Item -LiteralPath $bundle -Destination (Join-Path $payload "Mode3.vst3") -Recurse
    Copy-Item -LiteralPath $standalone -Destination (Join-Path $payload "Mode3.exe")
    Copy-Item -LiteralPath (Join-Path $projectDirectory "LICENSE") -Destination $payload
    Copy-Item -LiteralPath (Join-Path $projectDirectory "ThirdPartyNotices") -Destination $payload -Recurse
    $instructions = @"
Mode3 $version for Windows x64

INSTALL
1. Quit your DAW and extract the ZIP. This unsigned build targets Windows
   10 or 11 on an Intel or AMD PC with a 64-bit VST3 host.
2. Copy the whole Mode3.vst3 folder, including Contents, into
   C:\Program Files\Common Files\VST3\
   Windows may ask for administrator permission. Move any previous copy
   outside your plug-in folders first. Keep Mode3.exe outside the VST3 folder.
3. Reopen the DAW. Add Mode3 as an effect on an audio track.

ABLETON LIVE
In Settings (Preferences in older versions), open Plug-Ins and enable
Use VST3 Plug-In System Folders. Rescan if necessary. Search for Mode3 in
the Plug-Ins browser and drag it onto the track.
https://help.ableton.com/hc/en-us/articles/209071729

REAPER
Click FX on the track and search for Mode3. If missing, open Options >
Preferences > Plug-ins > VST, check the scan path and click Re-scan.
For an installation without administrator access, copy the entire
Mode3.vst3 folder to a folder you own and add its parent to that scan path.
https://dlx.reaper.fm/userguide/html/

FIRST LOOP
With HOST TRANSPORT displayed, click Capture and play a passage. Stop
playback or click Stop capture, then play again to hear the loop. Use
Clear audio to unload the loop and resume normal track input.
If REAPER shows ARA / HOST REGIONS, the host supplies the source. To try
Capture instead, use a regular insert with ARA disabled in REAPER's
Plug-ins > ARA preferences. Reopen REAPER and add a fresh instance.

STANDALONE AND BACKUPS
Run Mode3.exe separately and choose Load audio to work with a file.
Save your projects together with their imported and captured files.
Mode3 stores references by path. Captures and renders normally live in
Music\Mode3\Captures and Music\Mode3\Renders under your Windows account.

UNINSTALL
Quit the DAW and remove the installed Mode3.vst3 folder. You can remove
Mode3.exe separately. Your projects and saved WAVs remain in place.

See LICENSE and ThirdPartyNotices for terms. Use the matching Mode3
$version source archive for build instructions.
"@
    Set-Content -LiteralPath (Join-Path $payload "INSTALL.txt") -Value $instructions -Encoding utf8
    $binaryHash = (Get-FileHash -LiteralPath $binary -Algorithm SHA256).Hash.ToLowerInvariant()
    $standaloneHash = (Get-FileHash -LiteralPath $standalone -Algorithm SHA256).Hash.ToLowerInvariant()
    @"
Mode3 $version
Windows x64 VST3 and standalone, MSVC static runtime
VST3 binary SHA256  $binaryHash
Mode3.exe SHA256    $standaloneHash
"@ | Set-Content -LiteralPath (Join-Path $payload "BUILD-INFO.txt") -Encoding utf8

    # Hash every staged file, then check the actual ZIP contents after extraction.
    $payloadHashes = @{}
    foreach ($file in Get-ChildItem -LiteralPath $payload -Recurse -File) {
        $relative = $file.FullName.Substring($payload.Length + 1)
        $payloadHashes[$relative] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    }
    $stagedZip = Join-Path $staging "$artifactName.zip"
    Compress-Archive -LiteralPath $payload -DestinationPath $stagedZip -CompressionLevel Optimal
    $verification = Join-Path $staging "verified"
    Expand-Archive -LiteralPath $stagedZip -DestinationPath $verification
    $verifiedPayload = Join-Path $verification $artifactName
    $verifiedFiles = @(Get-ChildItem -LiteralPath $verifiedPayload -Recurse -File)
    if ($verifiedFiles.Count -ne $payloadHashes.Count) { throw "ZIP verification found a file-count mismatch." }
    foreach ($file in $verifiedFiles) {
        $relative = $file.FullName.Substring($verifiedPayload.Length + 1)
        if ((Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash -ne $payloadHashes[$relative]) {
            throw "ZIP verification failed for $relative"
        }
    }
    Move-Item -LiteralPath $stagedZip -Destination $zipPath
    $archiveHash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
    "$archiveHash  $artifactName.zip" | Set-Content -LiteralPath $checksumPath -Encoding ascii
    Write-Host "Created and verified: $zipPath"
    Write-Host "Checksum: $checksumPath"
} finally {
    Remove-Item -LiteralPath $staging -Recurse -Force
}
