// divax-port — libSceVideoOut + libSceSystemService HLE（DIVA X / CUSA02908）
// 用 DIVA X 的真 NID 注册。语义参考 shadPS4：
//   src/core/libraries/videoout/{video_out.cpp,video_out.h,buffer.h,videoout_error.h}
//   src/core/libraries/system/{systemservice.cpp,systemservice.h,systemservice_error.h}
// 结构体布局、错误码与 shadPS4 对齐。显示输出通过可注入后端下发，可本机测试。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstdint>

namespace divaft {

// 显示后端抽象：VideoOut HLE 把 open/注册缓冲/翻页/同步下发到此接口。
// runtime 可注入真正的 Vulkan/Turnip 后端；不注入则用一个记录型空后端。
struct DivaxBufferAttr {
  uint32_t pixel_format = 0;
  uint32_t tiling_mode = 0;
  int32_t aspect_ratio = 0;
  uint32_t width = 1920;
  uint32_t height = 1080;
  uint32_t pitch_in_pixel = 1920;
};

class DivaxVideoBackend {
 public:
  virtual ~DivaxVideoBackend() = default;
  virtual bool Open(uint32_t width, uint32_t height) = 0;
  virtual void Close() = 0;
  virtual void SetBufferAttribute(const DivaxBufferAttr& attr) = 0;
  virtual void RegisterBuffers(uint32_t start_index, const uint64_t* addrs, uint32_t num) = 0;
  virtual void UnregisterBuffers(uint32_t attr_index) = 0;
  virtual void Flip(int32_t buffer_index, int64_t flip_arg) = 0;
  virtual void WaitVblank() = 0;
  // 统计（供测试与 runtime 观察）
  virtual uint64_t flips() const = 0;
  virtual uint64_t cmdbufs() const = 0;
};

// 注册 libSceVideoOut（15 个）+ libSceSystemService（4 个），使用 DIVA X NID。
// backend 可为 nullptr（用内部记录型空后端）。返回成功注册条数。
size_t RegisterVideoOutDivaxHle(HleWire& wire, DivaxVideoBackend* backend = nullptr);
size_t RegisterSystemServiceDivaxHle(HleWire& wire);

// 供 runtime 注入系统服务事件。event_type 见 shadPS4 OrbisSystemServiceEventType
// （如 0x10000006=UrlOpen, 0x10000007=LaunchApp）。sceSystemServiceReceiveEvent 按 FIFO 取。
// param 指向事件参数区（会被拷贝，最多 param_size 字节；内部结构由调用方按 shadPS4 布局构造）。
void DivaxPushSystemServiceEvent(int32_t event_type, const void* param, uint32_t param_size);

// 供 runtime 观察翻页/命令缓冲计数（用注入的 backend 时直接读 backend）。
// 返回内部空后端的计数（若注入了 backend，这两个返回 0，直接查 backend）。
uint64_t DivaxVideoFlipCount();
uint64_t DivaxVideoCmdBufCount();

}  // namespace divaft
