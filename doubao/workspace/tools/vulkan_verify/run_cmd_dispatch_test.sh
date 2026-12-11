#!/bin/bash
# 结构化 VkCommand → 真实 vkCmd* 分派验证（lavapipe 软件 ICD）。
# 编译 test_vulkan_cmd_dispatch 并运行：真实翻译链 PM4→GfxIR→VkCommand
# 及 16 种手工命令，全部经分派器转成 vkCmd* 录制到 VkCommandBuffer 并提交执行。
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
VD="$ROOT/tools/vulkan_verify"
BIN=${BIN:-/tmp/test_vulkan_cmd_dispatch}
CXX=${CXX:-g++}

echo "===== [1/2] 编译 vkCmd 分派集成测试 ====="
"$CXX" -std=c++20 -O2 \
  -I "$ROOT/port/runtime/include" -I "$VD/include" \
  "$VD/test_vulkan_cmd_dispatch.cpp" "$VD/vulkan_cmd_dispatch.cpp" \
  "$ROOT/port/runtime/divax_vulkan_cmd.cpp" \
  "$ROOT/port/runtime/divax_gfx_ir.cpp" \
  "$ROOT/port/runtime/divax_pm4.cpp" \
  -lvulkan -o "$BIN"

echo "===== [2/2] lavapipe 运行（录制 + 提交 + 数据回读）====="
export VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/tmp/xdg}
mkdir -p "$XDG_RUNTIME_DIR"
"$BIN"

echo "===== CMD_DISPATCH_DONE ====="
