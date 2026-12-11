#!/bin/sh
# 参数化启动 bb-probe（GPU 模式 / lavapipe）。所有路径都可用环境变量覆盖。
#
#   GAME_DIR      游戏目录（含 eboot.bin / rom / sce_sys）   默认 /workspace/xhd-run
#   DATA_DIR      含 boot-linked.bin 与 content.bin 的目录   默认 /workspace/aot-out/.bbwork/data
#   REPO          仓库根（含 out/bb-probe）                  默认本脚本上两级
#   RUN_DIR       日志与手柄文件目录                          默认 /tmp/bb-run
#   DISPLAY       X 显示                                      默认 :77
#   TIMEOUT       外层 timeout（秒）                          默认 900
#   INNER_TIMEOUT bb-probe --timeout（秒）                    默认 800
#
# 用法：  sh ds/repro/run.sh
set -e

REPO=${REPO:-$(cd "$(dirname "$0")/../.." && pwd)}
GAME_DIR=${GAME_DIR:-/workspace/xhd-run}
DATA_DIR=${DATA_DIR:-/workspace/aot-out/.bbwork/data}
RUN_DIR=${RUN_DIR:-/tmp/bb-run}
DISPLAY=${DISPLAY:-:77}

mkdir -p "$RUN_DIR"
: > "$RUN_DIR/pad"

export BB_GAME_DIR="$GAME_DIR"
export BB_DMEM_MB=${BB_DMEM_MB:-12000}
export TU_DEBUG=${TU_DEBUG:-sysmem}
export BB_VBLANK_HZ=${BB_VBLANK_HZ:-240}
export BB_IMPORT_STUBS=${BB_IMPORT_STUBS:-1}
export BB_NO_GPU_PATCH=${BB_NO_GPU_PATCH:-1}
export VK_ICD_FILENAMES=${VK_ICD:-/usr/share/vulkan/icd.d/lvp_icd.json}
export BB_PAD_FILE="$RUN_DIR/pad"
export BB_PAD_QUIET=1
export DISPLAY
export SDL_VIDEODRIVER=x11
export BB_FRAME_STATS=${BB_FRAME_STATS:-1}

exec setsid timeout "${TIMEOUT:-900}" "$REPO/out/bb-probe" "$DATA_DIR/boot-linked.bin" \
    --content-profile "$DATA_DIR/content.bin" \
    --app0 "$GAME_DIR" --user "$GAME_DIR/user" --timeout "${INNER_TIMEOUT:-800}" \
    > "$RUN_DIR/run.log" 2>&1 < /dev/null
