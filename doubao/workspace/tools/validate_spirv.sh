#!/bin/bash
# 批量校验 shader_recompiler 产出的 SPIR-V（spirv-val）。
# 用法: bash tools/validate_spirv.sh <spv_dir> [sample_limit]
SPV_DIR=${1:-data/shader/spv}
LIMIT=${2:-0}

command -v spirv-val >/dev/null || { echo "spirv-val 未安装"; exit 2; }
mapfile -t FILES < <(find "$SPV_DIR" -type f -name '*.spv' | sort)
[ "$LIMIT" -gt 0 ] 2>/dev/null && FILES=("${FILES[@]:0:$LIMIT}")

total=${#FILES[@]}; ok=0; fail=0
declare -A ERR
for f in "${FILES[@]}"; do
  if err=$(spirv-val "$f" 2>&1); then
    ((ok++))
  else
    ((fail++))
    key=$(echo "$err" | head -1 | cut -c1-120)
    ERR["$key"]=$(( ${ERR["$key"]:-0} + 1 ))
  fi
done

echo "SPIR-V 批量校验: total=$total ok=$ok fail=$fail"
if [ ${#ERR[@]} -gt 0 ]; then
  echo "错误分布 (top10):"
  for k in "${!ERR[@]}"; do echo "  ${ERR[$k]}x  $k"; done | sort -rn | head -10
fi
[ "$ok" -gt 0 ] && [ "$fail" -eq 0 ] && exit 0 || exit 1
