# Configure a Windows x64 build with Visual Studio 2022 and pinned dependencies.
[CmdletBinding()]
param(
    [string]$BuildDirectory = "",
    [string]$JucePath = $env:JUCE_PATH,
    [string]$AraPath = $env:ARA_SDK_PATH
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest
if ($env:OS -ne "Windows_NT") { throw "Run this script on Windows." }
$projectDirectory = Split-Path -Parent $PSScriptRoot
if (-not $BuildDirectory) { $BuildDirectory = Join-Path $projectDirectory "build-windows" }
$BuildDirectory = [System.IO.Path]::GetFullPath($BuildDirectory)
$dependencies = Join-Path $projectDirectory "Dependencies"
New-Item -ItemType Directory -Path $dependencies -Force | Out-Null

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE." }
}

if (-not $JucePath) {
    $JucePath = Join-Path $dependencies "JUCE"
    if (-not (Test-Path (Join-Path $JucePath "CMakeLists.txt"))) {
        Invoke-Checked git @("clone", "--depth", "1", "--branch", "8.0.14",
                             "https://github.com/juce-framework/JUCE.git", $JucePath)
    }
}
$JucePath = [System.IO.Path]::GetFullPath($JucePath)
if (-not $AraPath) {
    $AraPath = Join-Path $dependencies "ARA_SDK"
    if (-not (Test-Path (Join-Path $AraPath "ARA_API/ARAInterface.h")) -or
        -not (Test-Path (Join-Path $AraPath "ARA_Library/Dispatch/ARAHostDispatch.cpp"))) {
        if (Test-Path (Join-Path $AraPath ".git")) {
            Invoke-Checked git @("-C", $AraPath, "submodule", "update", "--init", "--recursive")
        } else {
            Invoke-Checked git @("clone", "--depth", "1", "--branch", "releases/2.3.0",
                                 "--recurse-submodules", "--shallow-submodules",
                                 "https://github.com/Celemony/ARA_SDK.git", $AraPath)
        }
    }
}
$AraPath = [System.IO.Path]::GetFullPath($AraPath)

Invoke-Checked cmake @("-S", $projectDirectory, "-B", $BuildDirectory,
                       "-G", "Visual Studio 17 2022", "-A", "x64",
                       "-DJUCE_PATH=$JucePath", "-DARA_SDK_PATH=$AraPath",
                       "-DMODE3_BUILD_TESTS=ON", "-DMODE3_COPY_PLUGIN_AFTER_BUILD=OFF")
Write-Host "Configured. Build with: cmake --build `"$BuildDirectory`" --config Release --parallel 4"
Write-Host "Test with: ctest --test-dir `"$BuildDirectory`" -C Release --output-on-failure"
