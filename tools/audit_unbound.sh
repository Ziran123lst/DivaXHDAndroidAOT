#!/bin/sh
# 审计真实 eboot 中「导入了但 HLE 未绑定」的 NID；输出 TSV 到 stdout。
# 前置：先 `make -C port/runtime` 生成 build/libdivaxhle.a。
set -e
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
EBoot=${1:-/workspace/ext/base/CUSA02908/eboot.bin}
CONTRACT=${2:-$ROOT/data/contract_divax.tsv}
g++ -std=c++20 -O2 -pthread \
  -I$ROOT/port/runtime/include \
  -I$ROOT/../divaft-aot/divaft-port/runtime/include \
  $ROOT/tools/audit_unbound.cpp \
  $ROOT/port/runtime/build/libdivaxhle.a -o /tmp/divax_audit_unbound
exec /tmp/divax_audit_unbound "$EBoot" "$CONTRACT"
