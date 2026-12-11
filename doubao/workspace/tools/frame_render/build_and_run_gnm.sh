#!/usr/bin/env bash
# divaft — 由 GNM 驱动 HLE 的 PM4 包驱动真实 Vulkan 渲染
#
# 与 build_and_run.sh 的区别：那一版的手工构造 BindPipeline/PushConstants/Draw；
# 这一版**绘制命令来自 sceGnm* 写进 DCB 的 PM4 包**：
#   sceGnmDrawInitToDefaultContextState → sceGnmSetVsShader → sceGnmSetPsShader350
#   → sceGnmDrawIndexAuto → ParsePm4 → Pm4ToGfxIr → GfxIrToVulkan → 真实 vkCmd*
#
# 用法：
#   bash tools/frame_render/build_and_run_gnm.sh
#   SKIP_BUILD=1 bash tools/frame_render/build_and_run_gnm.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT_DIR="${OUT_DIR:-$ROOT/data/frame_render}"
BIN="${BIN:-/tmp/render_gnm_frame}"
SPV="$ROOT/data/shader/spv"
FR="$ROOT/tools/frame_render"
VD="$ROOT/tools/vulkan_verify"
RT="$ROOT/port/runtime"
REF="$ROOT/../divaft-aot/divaft-port/runtime"

export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/tmp/xdg}"
mkdir -p "$XDG_RUNTIME_DIR" "$OUT_DIR"

if [ "${SKIP_BUILD:-0}" -eq 0 ]; then
  echo "===== [1/3] 编译渲染器（含 GNM 驱动链）====="
  g++ -std=c++20 -O2 -DDIVAX_GNM \
    -I "$FR" -I "$RT/include" -I "$VD/include" -I "$REF/include" \
    "$FR/render_frame.cpp" "$FR/spirv_meta.cpp" "$FR/gnm_commands.cpp" \
    "$VD/vulkan_cmd_dispatch.cpp" \
    "$RT/divax_vulkan_cmd.cpp" "$RT/divax_gfx_ir.cpp" "$RT/divax_pm4.cpp" \
    "$RT/divax_pm4_emit.cpp" "$RT/hle_gnm_divax.cpp" "$RT/hle_videoout_system_divax.cpp" \
    "$RT/hle_stub.cpp" "$RT/divax_pm4_backend.cpp" "$REF/hle_wire.cpp" \
    -lvulkan -o "$BIN" 2>/dev/null || {
      # divax_pm4_backend.cpp 不存在时（旧版本）退回最小集合
      g++ -std=c++20 -O2 -DDIVAX_GNM \
        -I "$FR" -I "$RT/include" -I "$VD/include" -I "$REF/include" \
        "$FR/render_frame.cpp" "$FR/spirv_meta.cpp" "$FR/gnm_commands.cpp" \
        "$VD/vulkan_cmd_dispatch.cpp" \
        "$RT/divax_vulkan_cmd.cpp" "$RT/divax_gfx_ir.cpp" "$RT/divax_pm4.cpp" \
        "$RT/divax_pm4_emit.cpp" "$RT/hle_gnm_divax.cpp" "$RT/hle_videoout_system_divax.cpp" \
        "$RT/hle_stub.cpp" "$REF/hle_wire.cpp" \
        -lvulkan -o "$BIN"
    }
  echo "  $BIN OK"
else
  echo "===== [1/3] 跳过构建 ====="
fi

echo "===== [2/3] GNM 驱动构造 PM4 → 真实 Vulkan 渲染 ====="
cd "$ROOT"
"$BIN" \
  --gnm \
  --contract "$ROOT/data/contract_divax.tsv" \
  --fp "$SPV/058a04d6f2d2ef2e_fragment.gcn.spv" \
  --vp "$FR/fs_sprite.vert.spv" \
  --width 512 --height 512 \
  --dcb-out "$OUT_DIR/gnm_frame.dcb" \
  --out "$OUT_DIR/gnm_frame.ppm"

echo "===== [3/3] PPM → PNG ====="
python3 - "$OUT_DIR/gnm_frame.ppm" "$OUT_DIR/gnm_frame.png" <<'PY'
import sys
from PIL import Image
src, dst = sys.argv[1], sys.argv[2]
Image.open(src).save(dst)
print(f"  {dst} OK")
PY

echo "===== GNM_FRAME_DONE ====="
