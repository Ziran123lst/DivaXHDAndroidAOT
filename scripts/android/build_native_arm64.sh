#!/usr/bin/env bash
# Build native Android ARM64 engine libraries:
#   - libbbgpu.so   (shadPS4 Vulkan renderer + Turnip/Adreno optimizations, -O3 -march=armv8.1-a)
#   - libbbcpu.so   (AOT CPU runtime + host_call_arm64.S trampoline)
#   - libbbprobe.so (PS4 HLE runtime + NGS2 audio + FFmpeg video + JPEG export)
#
# Usage:
#   DEPS_PREFIX=/path/to/bionic_deps/prefix OUT_DIR=/path/to/out bash scripts/android/build_native_arm64.sh
set -euo pipefail

REPO_ROOT="$(cd -- "$(dirname -- "$0")/../.." && pwd)"
PREFIX="${PREFIX:-/data/user/0/com.agy/files/usr}"
export PATH="$PREFIX/bin:${PATH}"

DEPS_PREFIX="${DEPS_PREFIX:-$REPO_ROOT/.local-deps/prefix}"
BUILD_DIR="${BUILD_DIR:-$REPO_ROOT/out/android-arm64}"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/libs}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 6)}"

CC="${CC:-clang}"
CXX="${CXX:-clang++}"
AR="${AR:-llvm-ar}"
STRIP="${STRIP:-llvm-strip}"

COMMON_FLAGS="-target aarch64-linux-android30 -O3 -march=armv8.1-a -fomit-frame-pointer -fPIC"
# Host Boost is header-only for the headers bbport uses; cross-compile's Android
# sysroot does not include /usr/include, so add it explicitly (Termux has it in PREFIX).
INC_FLAGS="-I$DEPS_PREFIX/include -I$PREFIX/include"

mkdir -p "$BUILD_DIR/bbgpu" "$BUILD_DIR/bbcpu" "$BUILD_DIR/atrac9" "$BUILD_DIR/probe/c" "$BUILD_DIR/probe/ngs2" "$OUT_DIR"

echo "=== [1/4] Building libbbgpu.so (CMake + Ninja, -O3 -march=armv8.1-a) ==="
if [[ ! -f "$BUILD_DIR/bbgpu/build.ninja" ]]; then
    cmake -S "$REPO_ROOT/gpu" -B "$BUILD_DIR/bbgpu" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$CC" \
        -DCMAKE_CXX_COMPILER="$CXX" \
        -DCMAKE_C_FLAGS="$COMMON_FLAGS $INC_FLAGS" \
        -DCMAKE_CXX_FLAGS="$COMMON_FLAGS $INC_FLAGS" \
        -DCMAKE_PREFIX_PATH="$DEPS_PREFIX;$PREFIX" \
        -DANDROID=1 \
        -DCMAKE_HAVE_LIBC_PTHREAD=TRUE \
        -DTHREADS_PREFER_PTHREAD_FLAG=OFF \
        -DCMAKE_ANDROID_NDK=${DEPS_PREFIX%/bionic-prefix}/sdk/ndk/29.0.14206865 \
        -DCMAKE_MAKE_PROGRAM=$(command -v ninja) \
        -DCMAKE_ANDROID_API=30 \
        -DCMAKE_ANDROID_ARCH_ABI=arm64-v8a
fi
ninja -C "$BUILD_DIR/bbgpu" -j "$JOBS" bbgpu
cp -f "$BUILD_DIR/bbgpu/libbbgpu.so" "$BUILD_DIR/libbbgpu_unstripped.so"
"$STRIP" --strip-unneeded -o "$OUT_DIR/libbbgpu.so" "$BUILD_DIR/libbbgpu_unstripped.so"
echo "  -> $OUT_DIR/libbbgpu.so ($(du -h "$OUT_DIR/libbbgpu.so" | cut -f1))"

echo "=== [2/4] Building libbbcpu.so (guest_cpu_aot + guest_cpu_native + host_call_arm64) ==="
# IMPORTANT: Always link all three objects (guest_cpu_aot.o, guest_cpu_native.o, host_call_arm64.o).
# Omitting host_call_arm64.o causes unresolved symbol 'bbcpu_host_call' at runtime (black screen).
"$CXX" $COMMON_FLAGS -std=c++20 -fno-exceptions -fno-rtti \
    -DBB_AOT=1 -I"$REPO_ROOT/cpu" -I"$REPO_ROOT/src" $INC_FLAGS \
    -c "$REPO_ROOT/cpu/guest_cpu_aot.cpp" -o "$BUILD_DIR/bbcpu/guest_cpu_aot.o"
"$CXX" $COMMON_FLAGS -std=c++20 -fno-exceptions -fno-rtti \
    -DBB_AOT=1 -I"$REPO_ROOT/cpu" -I"$REPO_ROOT/src" $INC_FLAGS \
    -c "$REPO_ROOT/cpu/guest_cpu_native.cpp" -o "$BUILD_DIR/bbcpu/guest_cpu_native.o"
"$CC" $COMMON_FLAGS \
    -c "$REPO_ROOT/cpu/host_call_arm64.S" -o "$BUILD_DIR/bbcpu/host_call_arm64.o"
"$CXX" -target aarch64-linux-android30 -shared -Wl,-soname,libbbcpu.so \
    -o "$BUILD_DIR/bbcpu/libbbcpu_unstripped.so" \
    "$BUILD_DIR/bbcpu/guest_cpu_aot.o" \
    "$BUILD_DIR/bbcpu/guest_cpu_native.o" \
    "$BUILD_DIR/bbcpu/host_call_arm64.o" \
    -llog -ldl -lm
"$STRIP" --strip-unneeded -o "$OUT_DIR/libbbcpu.so" "$BUILD_DIR/bbcpu/libbbcpu_unstripped.so"
echo "  -> $OUT_DIR/libbbcpu.so ($(du -h "$OUT_DIR/libbbcpu.so" | cut -f1))"

echo "=== [3/4] Building libatrac9.a ==="
ATRAC9_OBJS=()
for f in "$REPO_ROOT"/third_party/LibAtrac9/C/src/*.c; do
    base="$(basename "$f" .c)"
    obj="$BUILD_DIR/atrac9/${base}.o"
    "$CC" $COMMON_FLAGS -I"$REPO_ROOT/third_party/LibAtrac9/C/src" -c "$f" -o "$obj"
    ATRAC9_OBJS+=("$obj")
done
"$AR" rcs "$BUILD_DIR/libatrac9.a" "${ATRAC9_OBJS[@]}"

echo "=== [4/4] Building libbbprobe.so (PS4 HLE + NGS2 + FFmpeg + JPEG, strict link) ==="
# Keep in sync with build.sh: all runtime*.c + probe.c + vulkan_smoke.c.
C_SRCS=()
for f in "$REPO_ROOT"/src/runtime*.c; do C_SRCS+=("$(basename "$f")"); done
C_SRCS+=(probe.c vulkan_smoke.c)
C_OBJS=()
for s in "${C_SRCS[@]}"; do
    obj="$BUILD_DIR/probe/c/${s%.c}.o"
    "$CC" $COMMON_FLAGS -D_GNU_SOURCE -DBB_AOT=1 \
        -I"$REPO_ROOT" -I"$REPO_ROOT/src" -I"$REPO_ROOT/cpu" -I"$REPO_ROOT/gpu/shim" \
        -I"$REPO_ROOT/third_party/LibAtrac9/C/src" $INC_FLAGS \
        -c "$REPO_ROOT/src/$s" -o "$obj"
    C_OBJS+=("$obj")
done

NGS2_SRCS=(ngs2_bridge.cpp ngs2_impl.cpp ngs2_mastering.cpp ngs2_sampler.cpp)
NGS2_OBJS=()
for s in "${NGS2_SRCS[@]}"; do
    obj="$BUILD_DIR/probe/ngs2/${s%.cpp}.o"
    # ngs2_bridge.cpp lives in src/, the ngs2_impl/mastering/sampler in src/ngs2/.
    srcfile="$REPO_ROOT/src/ngs2/$s"
    [[ -f "$srcfile" ]] || srcfile="$REPO_ROOT/src/$s"
    "$CXX" $COMMON_FLAGS -std=c++23 -D_GNU_SOURCE -DBB_AOT=1 \
        -I"$REPO_ROOT/src" -I"$REPO_ROOT/src/ngs2" -I"$REPO_ROOT/src/ngs2_compat" \
        -I"$REPO_ROOT/third_party/LibAtrac9/C/src" $INC_FLAGS \
        -c "$srcfile" -o "$obj"
    NGS2_OBJS+=("$obj")
done

# Strict link WITHOUT --allow-shlib-undefined to catch missing symbols at build time!
"$CXX" -target aarch64-linux-android30 -pie -fPIC \
    -Wl,-rpath,'$ORIGIN' -Wl,--export-dynamic \
    -o "$BUILD_DIR/libbbprobe_unstripped.so" \
    "${C_OBJS[@]}" "${NGS2_OBJS[@]}" \
    "$BUILD_DIR/libatrac9.a" \
    "$OUT_DIR/libbbcpu.so" "$OUT_DIR/libbbgpu.so" \
    -L"$DEPS_PREFIX/lib" -L"$PREFIX/lib" \
    -lavformat -lavcodec -lswscale -lswresample -lavutil \
    -lz -lm -ldl -llog -landroid
"$STRIP" --strip-unneeded -o "$OUT_DIR/libbbprobe.so" "$BUILD_DIR/libbbprobe_unstripped.so"
echo "  -> $OUT_DIR/libbbprobe.so ($(du -h "$OUT_DIR/libbbprobe.so" | cut -f1))"

echo "=== Verifying bbcpu_host_call export ==="
# Use llvm-nm (NDK) when available; accept both defined and indirect symbols.
NM="${NM:-$(command -v llvm-nm || command -v nm)}"
"$NM" -D "$OUT_DIR/libbbcpu.so" | grep -q "bbcpu_host_call" \
    || { echo "ERROR: bbcpu_host_call missing in libbbcpu.so!" >&2; exit 1; }
echo "ALL NATIVE ENGINE LIBRARIES BUILT & VERIFIED in $OUT_DIR"
