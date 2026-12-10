#!/usr/bin/env bash
# divaft — 离线首帧渲染：编译 + 跑通真实游戏 shader 出像素。
#
# 用真实 shader_ps4.farc 产物（GCN→SPIR-V）在真实 Vulkan（lavapipe）上渲染，
# 输出 PNG。顶点阶段是合成脚手架（真实顶点着色器依赖 GNM user data，离线无数据），
# 片元阶段是真实游戏着色器。
#
# 用法：
#   bash tools/frame_render/build_and_run.sh            # 编译 + 渲染 + 出图
#   SKIP_BUILD=1 bash tools/frame_render/build_and_run.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT_DIR="${OUT_DIR:-$ROOT/data/frame_render}"
BIN="${BIN:-/tmp/render_frame}"
SPV="$ROOT/data/shader/spv"
FR="$ROOT/tools/frame_render"

export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/tmp/xdg}"
mkdir -p "$XDG_RUNTIME_DIR" "$OUT_DIR"

echo "===== [1/4] 编译脚手架顶点着色器 ====="
if [ "${SKIP_BUILD:-0}" -eq 0 ]; then
  for v in fs_triangle fs_sprite; do
    glslangValidator -V "$FR/$v.vert" -o "$FR/$v.vert.spv" >/dev/null
    spirv-val "$FR/$v.vert.spv"
    echo "  $v.vert.spv OK"
  done

  echo "===== [2/4] 编译渲染器 ====="
  g++ -std=c++20 -O2 \
    -I "$FR" -I "$ROOT/port/runtime/include" -I "$ROOT/tools/vulkan_verify/include" \
    "$FR/render_frame.cpp" "$FR/spirv_meta.cpp" \
    "$ROOT/tools/vulkan_verify/vulkan_cmd_dispatch.cpp" \
    "$ROOT/port/runtime/divax_vulkan_cmd.cpp" \
    "$ROOT/port/runtime/divax_gfx_ir.cpp" \
    "$ROOT/port/runtime/divax_pm4.cpp" \
    -lvulkan -o "$BIN"
  echo "  $BIN OK"
else
  echo "  跳过"
  echo "===== [2/4] 跳过构建 ====="
fi

sha_of() {
  python3 - "$1" <<'PY'
import csv, sys
want = sys.argv[1]
for r in csv.DictReader(open("data/shader/program_index.tsv"), delimiter="\t"):
    if r["name"] == want:
        print(r["sha"]); break
PY
}

# 真实游戏 shader（名字来自 shader_ps4.farc manifest）
SPRITE=$(sha_of sprite.1000.fp)      # 精灵：纹理 × 顶点色
FUZZ=$(sha_of fuzz.0.fp)             # 柔光：4 次对角采样
EDGE=$(sha_of edge_fuzz..fp)         # 边缘柔化：5 次采样
TONE=$(sha_of pp_tech_demo_tone_map.0030000.fp)

echo "===== [3/4] 真实 shader 渲染 ====="
echo "  sprite.1000.fp        $SPRITE"
echo "  fuzz.0.fp             $FUZZ"
echo "  edge_fuzz..fp         $EDGE"
echo "  pp_tech_demo_tone_map $TONE"

# pass0: 精灵 —— 测试图案经真实 sprite 着色器
"$BIN" --fp "$SPV/${SPRITE}_fragment.gcn.spv" \
       --vp "$FR/fs_sprite.vert.spv" --out "$OUT_DIR/00_sprite.ppm"

# pass1: 柔光（后处理脚手架：attr0 = UV）
"$BIN" --fp "$SPV/${FUZZ}_fragment.gcn.spv" \
       --vp "$FR/fs_triangle.vert.spv" --out "$OUT_DIR/01_fuzz.ppm"

# pass2: 边缘柔化，吃 pass1 的结果 —— 多趟真实后处理链
"$BIN" --fp "$SPV/${EDGE}_fragment.gcn.spv" \
       --vp "$FR/fs_triangle.vert.spv" --input "$OUT_DIR/01_fuzz.ppm" \
       --out "$OUT_DIR/02_edge_fuzz.ppm"

# pass3: tone map
"$BIN" --fp "$SPV/${TONE}_fragment.gcn.spv" \
       --vp "$FR/fs_triangle.vert.spv" --input "$OUT_DIR/02_edge_fuzz.ppm" \
       --out "$OUT_DIR/03_tone_map.ppm"

echo "===== [4/4] PPM → PNG ====="
python3 - "$OUT_DIR" <<'PY'
import sys, os
from PIL import Image
d = sys.argv[1]
for f in sorted(os.listdir(d)):
    if f.endswith(".ppm"):
        src = os.path.join(d, f)
        dst = os.path.join(d, f[:-4] + ".png")
        Image.open(src).save(dst)
        print("  ", os.path.basename(dst))
PY

echo "===== FRAME_RENDER_DONE ====="
echo "输出目录: $OUT_DIR"
