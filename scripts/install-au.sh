#!/usr/bin/env bash
set -euo pipefail
project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:-$project_dir/build}"
component="$build_dir/Mode3_artefacts/Release/AU/Mode3.component"
if [[ ! -d "$component" ]]; then
    printf 'Build the Release AU first; not found: %s\n' "$component" >&2
    exit 1
fi
destination="$HOME/Library/Audio/Plug-Ins/Components/Mode3.component"
mkdir -p "$(dirname "$destination")"
if [[ -e "$destination" ]]; then
    printf 'An installed Mode3 already exists. Move it aside before installing this build.\n' >&2
    exit 1
fi
ditto "$component" "$destination"
printf 'Installed %s\nValidate with: auval -v aufx Md03 WAsh\n' "$destination"
