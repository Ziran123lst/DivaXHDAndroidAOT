#!/usr/bin/env bash
# One-command full Android ARM64 build:
#   1. Native engine (libbbgpu.so, libbbcpu.so, libbbprobe.so)
#   2. Launcher DEX (MainActivit2 + patched AndroidManifest.xml)
#   3. Zipaligned & v2/v3-signed APK + SHA-256
#
# Usage:
#   BASE_APK=releases/DIVA-Launcher-v20-PerfAudio.apk \
#   DEPS_PREFIX=/path/to/bionic_deps/prefix \
#   OUT_APK=releases/DIVA-Launcher-custom.apk \
#   bash scripts/android/build_all.sh
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "$0")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"

export BUILD_DIR="${BUILD_DIR:-$REPO_ROOT/out/android-arm64}"
export LIBS_DIR="${LIBS_DIR:-$BUILD_DIR/libs}"
export DEX_OUT="${DEX_OUT:-$BUILD_DIR/dex}"
export BASE_APK="${BASE_APK:-$REPO_ROOT/releases/DIVA-Launcher-v19-CustomLoadScreen-FullO3.apk}"
export OUT_APK="${OUT_APK:-$REPO_ROOT/releases/DIVA-Launcher-custom.apk}"

OUT_DIR="$LIBS_DIR" bash "$SCRIPT_DIR/build_native_arm64.sh"
BASE_APK="$BASE_APK" OUT_DIR="$DEX_OUT" bash "$SCRIPT_DIR/build_launcher_dex.sh"
BASE_APK="$BASE_APK" LIBS_DIR="$LIBS_DIR" DEX_DIR="$DEX_OUT/out" OUT_APK="$OUT_APK" \
    bash "$SCRIPT_DIR/package_apk.sh"
