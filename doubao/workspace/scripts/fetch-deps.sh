#!/usr/bin/env bash
# fetch-deps.sh — 拉取移植所需的全部上游源码与工具链
#
# 依据参考工程 divaft-port/aot/README.md 的构建配方整理。
# 默认只拉源码（快）；加 --toolchain 追加 LLVM / NDK（各 1~2 GB）。
#
# 用法：  ./fetch-deps.sh [工作目录] [--toolchain]
set -euo pipefail

WORK="${1:-$HOME/divax-work}"
TOOLCHAIN="${2:-}"
mkdir -p "$WORK"
cd "$WORK"

say() { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }

say "系统依赖"
if command -v apt-get >/dev/null; then
  sudo apt-get update -qq
  sudo apt-get install -y --no-install-recommends \
    zstd cmake ninja-build zlib1g-dev libzstd-dev libxml2-dev pkg-config \
    glslang-tools qemu-user unzip xvfb git python3 clang lld
else
  echo "非 Debian 系，请自行安装: cmake ninja zstd glslang qemu-user"
fi

say "1/4 AOT 重编译器 bb-recomp（通用，非血源专属）"
[ -d bb-recomp ] || git clone --depth 1 \
  https://github.com/ducvd89/Bloodborne-android-rebuild-tool bb-recomp

say "2/4 运行时引擎 Bloodborne-Android（AOT CPU + shadPS4 GPU + HLE + launcher）"
[ -d bb-android ] || git clone --depth 1 \
  https://github.com/ducvd89/Bloodborne-Android bb-android

say "3/4 参考工程（DIVA/FTDX 移植层，含 HLE 契约与补丁，用于对照复用）"
[ -d divaft-aot ] || git clone --depth 1 --filter=blob:none --sparse \
  https://github.com/Ziran123lst/divaft-aot divaft-aot
[ -d divaft-aot ] && ( cd divaft-aot && git sparse-checkout set --no-cone \
  '/*.md' '/divaft-port/**' >/dev/null 2>&1 || true )

say "4/4 上游参考实现"
[ -d shadPS4 ] || git clone --depth 1 https://github.com/shadps4-emu/shadPS4 shadPS4
[ -d FEX ]     || git clone --depth 1 https://github.com/FEX-Emu/FEX FEX

if [ "$TOOLCHAIN" = "--toolchain" ]; then
  say "工具链：Android NDK r30"
  if [ ! -d ndk ]; then
    curl -L -o ndk.zip https://dl.google.com/android/repository/android-ndk-r30-linux.zip
    unzip -q ndk.zip && mv android-ndk-r30 ndk && rm ndk.zip
  fi
  say "工具链：LLVM 23（bb-recomp 的 LLVM 后端要求，版本需与上游一致）"
  echo "  请按 bb-recomp/README 指定的版本下载，例如："
  echo "  curl -LO https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.3/LLVM-23.1.3-Linux-X64.tar.zst"
  echo "  tar --zstd -xf LLVM-23.1.3-Linux-X64.tar.zst"
fi

cat <<EOF

完成。目录: $WORK
  bb-recomp/     AOT 编译器（FEXCore 前端 → LLVM → AArch64 .so）
  bb-android/    运行时引擎
  divaft-aot/    参考工程的移植层（HLE 契约、补丁、脚本）
  shadPS4/       HLE 行为参考
  FEX/           指令语义参考

下一步：
  1. 确认已取得**解密**的 eboot.bin（见 docs/可行性评估.md 阶段 0）
  2. python3 tools/scan_eboot_imports.py eboot.bin --dump-raw 32
  3. python3 tools/diff_contract.py imports.tsv data/ref_contract_CUSA08053.tsv
EOF
