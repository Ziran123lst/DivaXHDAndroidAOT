// divax-port — 图像编解码 HLE（DIVA X / CUSA02908）
//
// 覆盖 Videodec2 (10)、PngDec (5)、PngEnc (4)、JpegDec (5)、JpegEnc (4)，共 28 个导入。
// PNG/JPEG 头解析为真实现；解码/编码返回"不支持"（未接 libpng/libjpeg/GPU 解码）。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstddef>
#include <cstdint>

namespace divaft {

struct DivaxImageInfo {
  uint32_t width = 0, height = 0, channels = 0, bit_depth = 0;
};

size_t RegisterCodecDivaxHle(HleWire& wire);

// 诊断/测试：解析 PNG 或 JPEG 头。
bool DivaxCodecParseHeader(const void* data, size_t size, bool png, DivaxImageInfo* out);
size_t DivaxCodecDecoderCount();
void DivaxCodecReset();

}  // namespace divaft
