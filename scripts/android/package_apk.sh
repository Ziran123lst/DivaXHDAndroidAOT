#!/usr/bin/env bash
# Repack, zipalign, and sign the DIVA Future Tone DX Android ARM64 Launcher APK.
#
# Usage:
#   BASE_APK=... LIBS_DIR=... DEX_DIR=... OUT_APK=releases/DIVA-Launcher-custom.apk \
#     bash scripts/android/package_apk.sh
set -euo pipefail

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

# DIVA X HD (CUSA02908) must never inherit the base APK's bundled payload: the
# v19 base ships FTDX (CUSA08053) boot-linked.bin (211,904,412 B) and libbbaot.so
# (46,672,288 B). If the user's data/game dir has no XHD payload, MainActivity's
# requirePayload() silently extracted these and booted FTDX code against XHD data,
# faulting early at guest+0x555370. Strip them so a missing payload fails loudly
# instead of running the wrong game. Set KEEP_BUNDLED_PAYLOAD=1 to override.
if [[ "${KEEP_BUNDLED_PAYLOAD:-0}" != "1" ]]; then
    echo "Removing inherited assets/payload/* (FTDX/CUSA08053) from APK"
    for a in boot-linked.bin libbbaot.so content.bin; do
        zip -q -d "$WORK_DIR/unsigned.apk" "assets/payload/$a" 2>/dev/null || true
    done
    # Drop the now-empty payload dir entry if present.
    zip -q -d "$WORK_DIR/unsigned.apk" "assets/payload/" 2>/dev/null || true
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
