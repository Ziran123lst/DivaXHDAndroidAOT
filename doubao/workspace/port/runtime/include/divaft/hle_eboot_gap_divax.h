// divax-port — eboot 实际导入但契约遗漏的 34 个 NID 补漏
//
// 审计发现：contract_divax.tsv 自称从 CUSA02908 eboot 导入分析生成，但 DivaxLoader
// 从同一 eboot 解析出的 461 个唯一导入 NID 中，有 34 个契约完全没有。其中 3 个是
// 出画面路径上的 Gnm 绘制函数（sceGnmSetCsShader / sceGnmSetPsShader /
// sceGnmDrawInitDefaultHardwareState200），1 个是存档挂载（sceSaveDataMount），
// 1 个是栈保护变量（g_stack_chk_guard），其余 29 个连 shadPS4 字典都查不到。
//
// 处理方式：全部绑定为记录型占位（返回 0 + 统计调用）。理由与 hle_unknown 一致：
// 与其让它们静默走 unbound，不如绑成可观测桩，首跑即可看到游戏是否真的调用。
// 有名字的 5 个用真名做标签，便于日志定位；这 34 个不与契约 606 重复（契约外）。
//
// 数据来源：data/eboot_gap.tsv（由 DivaxLoader 从 eboot.bin 导入表导出）。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>
#include <string>
#include <vector>

namespace divaft {

// 注册 34 个契约外 gap NID，返回绑定数。
size_t RegisterEbootGapDivaxHle(HleWire& wire);
size_t DivaxEbootGapCount();
// gap NID 列表（供 bootstrap 为它们分配宿主桩；契约 TSV 里没有这些 NID）。
const std::vector<std::string>& DivaxEbootGapNids();

}  // namespace divaft
