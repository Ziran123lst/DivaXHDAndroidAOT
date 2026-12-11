#!/bin/bash
# DIVA X shader 全链一键复现：farc 解密 → Shdr 提取 → GCN 切段 → SPIR-V 翻译 → 校验 → Vulkan 消费验证
#
# 前置依赖（本机需装）：
#   sudo apt-get install -y cmake ninja-build clang-18 libstdc++-14-dev \
#     glslang-tools mesa-vulkan-drivers vulkan-tools libvulkan-dev
#   pip3 install pycryptodome
# shadPS4 源码 + externals 子模块需先就位（见 third_party/shadps4）。
#
# 用法: bash tools/shader_full_pipeline.sh [--skip-build] [--skip-translate]
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
FARC=${FARC:-/workspace/ext/base/CUSA02908/rom/data/shader_ps4.farc}
SHADER_DIR="$ROOT/data/shader"
SKIP_BUILD=0; SKIP_TRANSLATE=0
for a in "$@"; do
  [ "$a" = "--skip-build" ] && SKIP_BUILD=1
  [ "$a" = "--skip-translate" ] && SKIP_TRANSLATE=1
done

echo "===== [1/7] 解密 farc → 明文 Shdr ====="
python3 "$ROOT/tools/shader_farc_extract.py" "$FARC" \
  --out "$SHADER_DIR/unique_shdr" --manifest "$SHADER_DIR/shader_manifest.tsv"

echo "===== [2/7] Shdr → 裸 GCN 指令段 ====="
python3 "$ROOT/tools/shader_gcn_extract.py" "$SHADER_DIR/unique_shdr" \
  --out "$SHADER_DIR/gcn" --manifest "$SHADER_DIR/gcn_manifest.tsv"

if [ "$SKIP_BUILD" -eq 0 ]; then
  echo "===== [3/7] 编译 shadPS4 shader_recompiler (host x86_64, Clang 18) ====="
  rm -rf "$ROOT/build/shader"
  cmake -S "$ROOT/shader_build" -B "$ROOT/build/shader" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER=clang++-18 -DCMAKE_C_COMPILER=clang-18
  cmake --build "$ROOT/build/shader" --target sbo_translate_test -j4
else
  echo "===== [3/7] 跳过构建 ====="
fi

if [ "$SKIP_TRANSLATE" -eq 0 ]; then
  echo "===== [4/7] GCN → SPIR-V 批量翻译 ====="
  export XDG_DATA_HOME=${XDG_DATA_HOME:-/tmp/shadps4-data}
  mkdir -p "$XDG_DATA_HOME"
  rm -rf "$SHADER_DIR/spv"
  "$ROOT/build/shader/sbo_translate_test" "$SHADER_DIR/gcn" "$SHADER_DIR/spv" \
    > "$SHADER_DIR/translate.log" 2>&1
  grep -E 'SBO_TRANSLATE_SUMMARY|TEST_PASS' "$SHADER_DIR/translate.log"
else
  echo "===== [4/7] 跳过翻译 ====="
fi

echo "===== [5/7] spirv-val 全量校验 ====="
bash "$ROOT/tools/validate_spirv.sh" "$SHADER_DIR/spv"

echo "===== [6/7] lavapipe VkShaderModule 全量消费验证 ====="
g++ -std=c++20 -O2 "$ROOT/tools/vulkan_verify/test_shader_module.cpp" -lvulkan -o /tmp/test_shader_module
export VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/tmp/xdg}; mkdir -p "$XDG_RUNTIME_DIR"
/tmp/test_shader_module "$SHADER_DIR/spv"

echo "===== [7/7] 结构分析：特征槽位 + pipeline layout 复用 ====="
python3 "$ROOT/tools/shader_permutation.py" --verify
python3 "$ROOT/tools/shader_layout_probe.py" --verify

echo "===== PIPELINE_DONE ====="
