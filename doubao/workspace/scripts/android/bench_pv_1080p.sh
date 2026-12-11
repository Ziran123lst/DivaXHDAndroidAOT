#!/usr/bin/env bash
# Deterministic 1080p native 3D PV benchmark & profiling harness for Android ARM64.
# Boots CUSA08053 headless -> Rhythm Game -> Weekender Girl 3D PV with scripted pad input,
# and prints Frame stats / Frame pacing / Draw preparation / Stall metrics.
#
# Usage:
#   GAME_DIR=/path/to/CUSA08053 LIBS_DIR=/path/to/libs ASSETS_DIR=/path/to/apk_assets \
#     bash scripts/android/bench_pv_1080p.sh <run_name> [timeout_sec] [EXTRA_ENV=VAL ...]
set -euo pipefail

PREFIX="${PREFIX:-/data/user/0/com.agy/files/usr}"
export PATH="$PREFIX/bin:${PATH}"

NAME="${1:-bench}"
TMO="${2:-80}"
shift $(( $# >= 2 ? 2 : $# ))

GAME_DIR="${GAME_DIR:?Set GAME_DIR=/path/to/CUSA08053}"
LIBS_DIR="${LIBS_DIR:?Set LIBS_DIR=/path/to/built/libs}"
ASSETS_DIR="${ASSETS_DIR:?Set ASSETS_DIR=/path/to/unpacked/apk/assets}"
WORK_ROOT="${WORK_ROOT:-/tmp/divaft_bench}"

DIAG="$WORK_ROOT/$NAME"
rm -rf "$DIAG"
mkdir -p "$DIAG/dump" "$DIAG/user"
printf "\n" > "$DIAG/pad.state"

(
    press() { echo "$1" > "$DIAG/pad.state"; sleep 0.25; printf "\n" > "$DIAG/pad.state"; }
    sleep 24
    press circle; sleep 3.5
    press circle; sleep 4.0
    press down;   sleep 0.6
    press down;   sleep 0.6
    press circle; sleep 3.5
    press circle; sleep 1.8
    press circle; sleep 1.2
    press circle; sleep 1.2
    press circle
    sleep 24.0
    touch "$DIAG/final.trig"
) &
FPID=$!

cd "$DIAG"
env LD_LIBRARY_PATH="$LIBS_DIR" \
    HOME="$DIAG" XDG_DATA_HOME="$DIAG" XDG_CONFIG_HOME="$DIAG" XDG_CACHE_HOME="$DIAG" TMPDIR="$DIAG" \
    BB_AOT="$ASSETS_DIR/payload/libbbaot.so" \
    BB_VULKAN_DRIVER="$ASSETS_DIR/driver/libvulkan_freedreno.so" \
    BB_PAD_FILE="$DIAG/pad.state" BB_PAD_QUIET=1 BB_ANDROID_INPUT=1 \
    BB_IMPORT_STUBS=1 BB_DRAW_PIPE=1 BB_HONEST_LABELS=1 \
    BB_UPSCALER=none BB_UPSCALE_PRESET=3 BB_FAST_CLEAR_CS=1 \
    BB_VBLANK_HZ=240 BB_FRAME_STATS=1 \
    BB_DUMP_DIR="$DIAG/dump" BB_FINAL_DUMP_TRIGGER="$DIAG/final.trig" \
    "$@" \
    "$LIBS_DIR/libbbprobe.so" \
    "$ASSETS_DIR/payload/boot-linked.bin" \
    --app0 "$GAME_DIR" \
    --content-profile "$ASSETS_DIR/payload/content.bin" \
    --timeout "$TMO" > "$DIAG/run.log" 2>&1 || true

kill "$FPID" 2>/dev/null || true
wait "$FPID" 2>/dev/null || true

grep -E "Frame stats:|Stall:|Frame pacing:|Draw pipe:|Draw preparation:|GPU:" "$DIAG/run.log" | tail -n 30 | cut -c1-340
