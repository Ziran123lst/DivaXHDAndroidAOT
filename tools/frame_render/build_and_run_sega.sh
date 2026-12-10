#!/usr/bin/env bash
# divaft — SEGA logo 开场画面：真实游戏资源 → 真实 sprite shader → 真实 Vulkan → PNG
#
# 资源来自零售 CUSA02908 的 spr_adv_cmn.farc：
#   SPR_ADV_CMN_LOGO_SEGA → tex[7] SPRTEX_ADV_CMN_MERGE_NOCOMP_1 (2048x1024 RGBA8)
#   UV=(0.4092,0.3652)-(0.7334,0.7012) → 664x344 "Presented by SEGA"
# 解密链：FARC → AES-128-ECB("project_diva.bin") → GZip（与 shader/model 一致）。
# SpriteSet 结构解析用 C#（tools/sprite_probe，只解析不依赖 Windows Native DLL）。
# 渲染用真实游戏片元 shader sprite.1000.fp（GCN→SPIR-V），lavapipe 软件 Vulkan。
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT_DIR="$ROOT/data/frame_render"
SPV="$ROOT/data/shader/spv"
FR="$ROOT/tools/frame_render"
DOTNET=/opt/dotnet8/dotnet
FARC=/workspace/ext/base/CUSA02908/rom/data/spr_adv_cmn.farc

export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/tmp/xdg}"
mkdir -p "$XDG_RUNTIME_DIR" "$OUT_DIR"

echo "===== [1/5] 编译 C# sprite_probe（解析 SpriteSet） ====="
(cd "$ROOT/tools/sprite_probe" && $DOTNET build -c Release -v q --nologo)

echo "===== [2/5] 解密真实资源 + UV 裁切 + 白底合成 ====="
python3 "$ROOT/tools/sega_logo_extract.py" --auto --farc "$FARC"

echo "===== [3/5] 编译渲染器（如需要） ====="
BIN=/tmp/render_frame
if [ ! -x "$BIN" ]; then
  g++ -std=c++20 -O2 \
    -I "$FR" -I "$ROOT/port/runtime/include" -I "$ROOT/tools/vulkan_verify/include" \
    "$FR/render_frame.cpp" "$FR/spirv_meta.cpp" \
    "$ROOT/tools/vulkan_verify/vulkan_cmd_dispatch.cpp" \
    "$ROOT/port/runtime/divax_vulkan_cmd.cpp" \
    "$ROOT/port/runtime/divax_gfx_ir.cpp" \
    "$ROOT/port/runtime/divax_pm4.cpp" \
    -lvulkan -o "$BIN"
fi
echo "  $BIN OK"

echo "===== [4/5] 真实 sprite shader 渲染 SEGA logo ====="
SPRITE=$(python3 - "$ROOT" <<'PY'
import csv, sys
for r in csv.DictReader(open(sys.argv[1]+"/data/shader/program_index.tsv"), delimiter="\t"):
    if r["name"] == "sprite.1000.fp":
        print(r["sha"]); break
PY
)
echo "  sprite.1000.fp = $SPRITE"
"$BIN" --fp "$SPV/${SPRITE}_fragment.gcn.spv" \
       --vp "$FR/fs_sprite.vert.spv" \
       --input "$OUT_DIR/sega_logo_splash.ppm" \
       --out "$OUT_DIR/sega_logo_render.ppm" \
       --width 1280 --height 720

echo "===== [5/5] PPM → PNG ====="
python3 - "$OUT_DIR" <<'PY'
import sys, os
from PIL import Image
d = sys.argv[1]
Image.open(os.path.join(d, "sega_logo_render.ppm")).save(os.path.join(d, "sega_logo_render.png"))
print("  ", os.path.join(d, "sega_logo_render.png"))
PY

echo "===== SEGA_LOGO_DONE ====="
echo "输出: $OUT_DIR/sega_logo_render.png"
