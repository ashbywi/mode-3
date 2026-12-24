#!/usr/bin/env bash
set -euo pipefail
project="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="${BUILD_DIR:-$project/build}"
dependencies="$project/Dependencies"

platform=()
case "$(uname -s)" in
    Darwin) platform+=('-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64' -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0) ;;
    Linux)  platform+=(-DCMAKE_POSITION_INDEPENDENT_CODE=ON) ;;
    *) echo 'Use this script on macOS or Linux. For Windows use bootstrap-windows.ps1.' >&2; exit 1 ;;
esac

if [[ -z "${JUCE_PATH:-}" ]]; then
    JUCE_PATH="$dependencies/JUCE"
    if [[ ! -f "$JUCE_PATH/CMakeLists.txt" ]]; then
        mkdir -p "$dependencies"
        git clone --depth 1 --branch 8.0.14 https://github.com/juce-framework/JUCE.git "$JUCE_PATH"
    fi
fi
if [[ -z "${ARA_SDK_PATH:-}" ]]; then
    ARA_SDK_PATH="$dependencies/ARA_SDK"
    if [[ ! -f "$ARA_SDK_PATH/ARA_API/ARAInterface.h" || ! -f "$ARA_SDK_PATH/ARA_Library/Dispatch/ARAHostDispatch.cpp" ]]; then
        mkdir -p "$dependencies"
        if [[ -e "$ARA_SDK_PATH/.git" ]]; then
            git -C "$ARA_SDK_PATH" submodule update --init --recursive
        else
            git clone --depth 1 --branch releases/2.3.0 --recurse-submodules --shallow-submodules \
                https://github.com/Celemony/ARA_SDK.git "$ARA_SDK_PATH"
        fi
    fi
fi

cmake -S "$project" -B "$build" -DCMAKE_BUILD_TYPE=Release \
    -DJUCE_PATH="$JUCE_PATH" -DARA_SDK_PATH="$ARA_SDK_PATH" \
    -DMODE3_BUILD_TESTS=ON -DMODE3_COPY_PLUGIN_AFTER_BUILD=OFF "${platform[@]}" "$@"
printf '\nConfigured. Build with: cmake --build "%s" --config Release --parallel 4\n' "$build"
