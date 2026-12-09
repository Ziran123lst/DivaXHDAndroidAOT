// divax-port — 音频类 HLE（DIVA X / CUSA02908）
//
// 覆盖 libSceNgs2 (11)、Audio3d (13)、AudioIn (3)，共 27 个导入。
// 句柄图与校验是真实现；合成与采集输出静音（没有音频后端）。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>
#include <cstdint>

namespace divaft {

size_t RegisterAudioDivaxHle(HleWire& wire);

// 诊断：存活节点数、已渲染帧数。
size_t DivaxAudioNodeCount();
uint64_t DivaxAudioRenderedFrames();
void DivaxAudioReset();

}  // namespace divaft
