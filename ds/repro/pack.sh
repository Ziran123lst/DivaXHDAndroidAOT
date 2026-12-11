#!/bin/sh
# 打一个「离线复现包」，给另一台机器 / 另一个 AI 用。
#
#   sh ds/repro/pack.sh /tmp/bbpack            # 默认不含 rom（8.4 GB）
#   WITH_ROM=1 sh ds/repro/pack.sh /tmp/bbpack # 含 rom，体积约 9 GB
#
# 产物：/tmp/bbpack/{bin,data,game,ds,MANIFEST.txt}.tar.zst
# 注意：rom/ 与 eboot.bin 是游戏本体，只在你自己控制的机器之间传，不要公开。
set -e

OUT=${1:-/tmp/bbpack}
REPO=${REPO:-$(cd "$(dirname "$0")/../.." && pwd)}
GAME_DIR=${GAME_DIR:-/workspace/xhd-run}
DATA_DIR=${DATA_DIR:-/workspace/aot-out/.bbwork/data}

rm -rf "$OUT"
mkdir -p "$OUT/bin" "$OUT/data" "$OUT/game"

cp "$REPO/out/bb-probe" "$OUT/bin/"
cp "$REPO/out/gpu/libbbgpu.so" "$OUT/bin/"
cp "$DATA_DIR/boot-linked.bin" "$DATA_DIR/content.bin" "$OUT/data/"
cp -r "$REPO/ds" "$OUT/ds"

if [ "${WITH_ROM:-0}" = "1" ]; then
    cp -r "$GAME_DIR"/. "$OUT/game/"
else
    # 不含 rom，但保留目录结构，便于对拍路径
    mkdir -p "$OUT/game"
    for d in sce_module sce_sys; do cp -r "$GAME_DIR/$d" "$OUT/game/" 2>/dev/null || true; done
    cp "$GAME_DIR"/*.plt "$OUT/game/" 2>/dev/null || true
    echo "rom/ 与 eboot.bin 未打包（WITH_ROM=1 可包含）" > "$OUT/game/MISSING.txt"
fi

{
    echo "created: $(date -Is)"
    echo "host: $(uname -a)"
    echo "repo commit: $(git -C "$REPO" rev-parse --short HEAD 2>/dev/null)"
    echo "with_rom: ${WITH_ROM:-0}"
    echo "--- sizes ---"
    du -sh "$OUT"/* 2>/dev/null
    echo "--- sha256 ---"
    find "$OUT" -type f -size +1M -exec sha256sum {} \;
} > "$OUT/MANIFEST.txt"

tar -C "$(dirname "$OUT")" -cf - "$(basename "$OUT")" | zstd -T0 -3 -o "$OUT.tar.zst" 2>/dev/null \
    || tar -C "$(dirname "$OUT")" -czf "$OUT.tar.gz" "$(basename "$OUT")"

echo "done:"
ls -lh "$OUT".tar.* 2>/dev/null
