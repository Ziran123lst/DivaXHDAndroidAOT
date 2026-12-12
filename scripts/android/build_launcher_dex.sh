#!/usr/bin/env bash
# Compile MainActivit2.java (non-invasive subclass of original MainActivity)
# using lightweight Android compile stubs + d8, and patch AndroidManifest.xml
# to launch MainActivit2 while preserving 100% of original MainActivity UI.
#
# Usage:
#   BASE_APK=/path/to/base.apk OUT_DIR=/path/to/dex_out bash scripts/android/build_launcher_dex.sh
set -euo pipefail

REPO_ROOT="$(cd -- "$(dirname -- "$0")/../.." && pwd)"
PREFIX="${PREFIX:-/data/user/0/com.agy/files/usr}"
export JAVA_HOME="${JAVA_HOME:-$PREFIX/lib/jvm/java-21-openjdk}"
export PATH="$JAVA_HOME/bin:$PREFIX/bin:${PATH}"

BASE_APK="${BASE_APK:?Set BASE_APK=/path/to/base-launcher.apk}"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/out/android-arm64/dex}"
STUBS_DIR="$REPO_ROOT/divaft-port/aot/launcher/stubs"
SRC_JAVA="$REPO_ROOT/divaft-port/aot/launcher/MainActivit2.java"

D8_CMD="${D8_CMD:-$(command -v d8 || true)}"
if [[ -z "$D8_CMD" ]]; then
    echo "ERROR: 'd8' not found in PATH. Install via: pkg install d8" >&2
    exit 1
fi

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/stub_cls" "$OUT_DIR/app_cls" "$OUT_DIR/out"

echo "=== [1/4] Extracting base classes.dex & AndroidManifest.xml ==="
unzip -q -o "$BASE_APK" classes.dex AndroidManifest.xml -d "$OUT_DIR"
mv "$OUT_DIR/classes.dex" "$OUT_DIR/orig.dex"

echo "=== [2/4] Compiling Android compile-time stubs ==="
mapfile -t STUB_FILES < <(find "$STUBS_DIR" -name '*.java' | sort)
javac --release 11 -d "$OUT_DIR/stub_cls" "${STUB_FILES[@]}"

echo "=== [3/4] Compiling MainActivit2.java & merging into classes.dex via d8 ==="
javac --release 11 -cp "$OUT_DIR/stub_cls" -d "$OUT_DIR/app_cls" "$SRC_JAVA"
# The base APK may ship a recent classes.dex (e.g. dex 039). d8 refuses to merge
# a newer dex with a low --min-api ("Dex file with version '39' cannot be used
# with min sdk level 'O'"). Default to a level that accepts modern dex and allow
# overriding via MIN_API for older base APKs.
MIN_API="${MIN_API:-35}"
echo "d8 min-api=$MIN_API"
"$D8_CMD" --min-api "$MIN_API" --output "$OUT_DIR/out" \
    "$OUT_DIR/orig.dex" "$OUT_DIR"/app_cls/com/divaft/launcher/*.class

echo "=== [4/4] Patching AndroidManifest.xml (MainActivity -> MainActivit2, exact 12-char UTF-16LE) ==="
python3 - "$OUT_DIR/AndroidManifest.xml" "$OUT_DIR/out/AndroidManifest.xml" <<'PY'
import sys
src_path, dst_path = sys.argv[1], sys.argv[2]
data = open(src_path, "rb").read()
old = "MainActivity".encode("utf-16le")
new = "MainActivit2".encode("utf-16le")
assert len(old) == len(new)
count = data.count(old)
if count == 0:
    # Already patched?
    if data.count(new) > 0:
        open(dst_path, "wb").write(data)
        print("AndroidManifest.xml already references MainActivit2")
        sys.exit(0)
    raise SystemExit("ERROR: MainActivity UTF-16LE string not found in AndroidManifest.xml")
patched = data.replace(old, new)
open(dst_path, "wb").write(patched)
print(f"Patched {count} occurrence(s) of MainActivity -> MainActivit2 in AndroidManifest.xml")
PY

echo "DEX & Manifest ready in $OUT_DIR/out/"
ls -lh "$OUT_DIR/out/classes.dex" "$OUT_DIR/out/AndroidManifest.xml"
