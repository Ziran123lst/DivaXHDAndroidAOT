#!/usr/bin/env bash
# Repack, zipalign, and sign the DIVA Future Tone DX Android ARM64 Launcher APK.
#
# Usage:
#   BASE_APK=... LIBS_DIR=... DEX_DIR=... OUT_APK=releases/DIVA-Launcher-custom.apk \
#     bash scripts/android/package_apk.sh
set -euo pipefail

REPO_ROOT="$(cd -- "$(dirname -- "$0")/../.." && pwd)"
PREFIX="${PREFIX:-/data/user/0/com.agy/files/usr}"
export JAVA_HOME="${JAVA_HOME:-$PREFIX/lib/jvm/java-21-openjdk}"
export PATH="$JAVA_HOME/bin:$PREFIX/bin:${PATH}"

BASE_APK="${BASE_APK:?Set BASE_APK=/path/to/base-launcher.apk}"
LIBS_DIR="${LIBS_DIR:?Set LIBS_DIR=/path/to/built/libs}"
DEX_DIR="${DEX_DIR:-}"
OUT_APK="${OUT_APK:?Set OUT_APK=/path/to/output.apk}"
KEYSTORE="${KEYSTORE:-$HOME/.android/debug.keystore}"
KEY_ALIAS="${KEY_ALIAS:-androiddebugkey}"
KEY_PASS="${KEY_PASS:-android}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

echo "=== [1/4] Staging APK contents ==="
cp "$BASE_APK" "$WORK_DIR/unsigned.apk"
mkdir -p "$WORK_DIR/stage/lib/arm64-v8a"
for lib in libbbgpu.so libbbcpu.so libbbprobe.so; do
    if [[ -f "$LIBS_DIR/$lib" ]]; then
        cp -f "$LIBS_DIR/$lib" "$WORK_DIR/stage/lib/arm64-v8a/$lib"
    fi
done
if [[ -n "$DEX_DIR" ]]; then
    [[ -f "$DEX_DIR/classes.dex" ]] && cp -f "$DEX_DIR/classes.dex" "$WORK_DIR/stage/classes.dex"
    [[ -f "$DEX_DIR/AndroidManifest.xml" ]] && cp -f "$DEX_DIR/AndroidManifest.xml" "$WORK_DIR/stage/AndroidManifest.xml"
fi

echo "=== [2/4] Updating APK archive (store .so uncompressed for Android mmap) ==="
# Remove old signature files
zip -q -d "$WORK_DIR/unsigned.apk" "META-INF/*" 2>/dev/null || true

# Replace the base APK's bundled FTDX (CUSA08053) payload with the real DIVA X HD
# (CUSA02908) payload. The v19 base ships FTDX boot-linked.bin (211,904,412 B) and
# libbbaot.so (46,672,288 B); booting those against XHD data faults at guest+0x555370.
# MainActivity.requirePayload() reads assets/payload/* as its final fallback, so we
# ship the correct XHD triple there and the app extracts it directly from the APK.
XHD_ASSETS_DIR="${XHD_ASSETS_DIR:-$REPO_ROOT/divaft-port/aot/launcher/assets/payload}"
if [[ "${KEEP_BUNDLED_PAYLOAD:-0}" != "1" ]]; then
    echo "Replacing inherited payload with CUSA02908 from $XHD_ASSETS_DIR"
    # Remove the FTDX payload inherited from the base APK.
    for a in boot-linked.bin libbbaot.so content.bin; do
        zip -q -d "$WORK_DIR/unsigned.apk" "assets/payload/$a" 2>/dev/null || true
    done
    # Stage the real XHD payload under assets/payload/ and zip it in (deflated;
    # MainActivity extracts it to files/payload/ on first launch via requirePayload).
    rm -rf "$WORK_DIR/stage/assets/payload"
    mkdir -p "$WORK_DIR/stage/assets/payload"
    for a in boot-linked.bin libbbaot.so content.bin; do
        [[ -f "$XHD_ASSETS_DIR/$a" ]] || { echo "ERROR: missing XHD payload $XHD_ASSETS_DIR/$a" >&2; exit 1; }
        cp -f "$XHD_ASSETS_DIR/$a" "$WORK_DIR/stage/assets/payload/$a"
    done
    (cd "$WORK_DIR/stage" && zip -q -u "$WORK_DIR/unsigned.apk" assets/payload/boot-linked.bin \
        assets/payload/libbbaot.so assets/payload/content.bin)
fi
(
    cd "$WORK_DIR/stage"
    if [[ -d lib ]]; then
        zip -q -0 -u "$WORK_DIR/unsigned.apk" lib/arm64-v8a/*.so
    fi
    [[ -f classes.dex ]] && zip -q -u "$WORK_DIR/unsigned.apk" classes.dex
    [[ -f AndroidManifest.xml ]] && zip -q -u "$WORK_DIR/unsigned.apk" AndroidManifest.xml
)

echo "=== [3/4] Running zipalign -p 4 ==="
zipalign -f -p 4 "$WORK_DIR/unsigned.apk" "$WORK_DIR/aligned.apk"

echo "=== [4/4] Signing with apksigner (v2/v3) & generating SHA-256 ==="
if [[ ! -f "$KEYSTORE" ]]; then
    mkdir -p "$(dirname "$KEYSTORE")"
    keytool -genkeypair -v -keystore "$KEYSTORE" -storepass "$KEY_PASS" \
        -alias "$KEY_ALIAS" -keypass "$KEY_PASS" -keyalg RSA -keysize 2048 \
        -validity 10000 -dname "CN=DIVA-AOT,O=Android,C=US"
fi

mkdir -p "$(dirname "$OUT_APK")"
apksigner sign --ks "$KEYSTORE" --ks-key-alias "$KEY_ALIAS" \
    --ks-pass "pass:$KEY_PASS" --key-pass "pass:$KEY_PASS" \
    --out "$OUT_APK" "$WORK_DIR/aligned.apk"

apksigner verify --verbose "$OUT_APK" | grep -E "Verifies|Verified using"
sha256sum "$OUT_APK" | tee "${OUT_APK}.sha256"
echo "APK ready: $OUT_APK ($(du -h "$OUT_APK" | cut -f1))"
