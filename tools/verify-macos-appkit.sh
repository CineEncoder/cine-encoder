#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

if [[ "$(uname -s)" != Darwin ]]; then
    echo "Run this verification on macOS from a logged-in desktop session." >&2
    exit 1
fi

source_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:-$source_dir/builddir/macos-verify}"
mkdir -p "$build_dir"
build_dir="$(cd "$build_dir" && pwd)"
log="$build_dir/appkit-verification.log"

verify() {
    sw_vers
    xcodebuild -version
    cmake --version

    ffmpeg_args=()
    if [[ -n "${FFMPEG_ROOT:-}" ]]; then
        ffmpeg_args+=("-DFFMPEG_ROOT=$FFMPEG_ROOT")
    fi
    cmake -S "$source_dir" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 -DBUILD_TESTING=ON \
        -DCINE_MACOS_WORKSPACE_SMOKE=ON ${ffmpeg_args[@]+"${ffmpeg_args[@]}"}
    cmake --build "$build_dir" --config Release --parallel 4

    bundle="$build_dir/CineEncoder.app/Contents"
    if [[ -d "$build_dir/Release/CineEncoder.app/Contents" ]]; then
        bundle="$build_dir/Release/CineEncoder.app/Contents"
    fi
    plutil -lint "$bundle/Info.plist"
    test "$(plutil -extract CFBundleExecutable raw "$bundle/Info.plist")" = cine_encoder
    test "$(plutil -extract CFBundleDisplayName raw "$bundle/Info.plist")" = "Cine Encoder"
    test "$(plutil -extract LSMinimumSystemVersion raw "$bundle/Info.plist")" = 12.0
    test -x "$bundle/MacOS/cine_encoder"
    local mach_o
    mach_o="$(xcrun vtool -show-build "$bundle/MacOS/cine_encoder")"
    printf '%s\n' "$mach_o"
    grep -Eq 'minos[[:space:]]+12\.0([[:space:]]|$)' <<< "$mach_o"

    local tests
    tests="$(ctest --test-dir "$build_dir" -C Release -N -R '^macos_workspace_smoke$')"
    printf '%s\n' "$tests"
    if ! grep -Eq 'Test +#[0-9]+: macos_workspace_smoke$' <<< "$tests"; then
        echo "macos_workspace_smoke was not registered." >&2
        return 1
    fi
    if ! grep -Eq 'Test +#[0-9]+: macos_preview_fixture$' <<< "$tests"; then
        echo "The AppKit smoke test has no media fixture. Install ffmpeg or ffmpeg7, or set FFMPEG_ROOT." >&2
        return 1
    fi
    local screenshots
    mkdir -p "$build_dir/appkit-screenshots"
    screenshots="$(mktemp -d "$build_dir/appkit-screenshots/run.XXXXXXXX")"
    printf 'Workspace screenshots: %s\n' "$screenshots"
    CINE_APPKIT_SCREENSHOTS="$screenshots" \
        ctest --test-dir "$build_dir" -C Release --output-on-failure
}

printf 'Verification log: %s\n' "$log"
verify 2>&1 | tee "$log"
