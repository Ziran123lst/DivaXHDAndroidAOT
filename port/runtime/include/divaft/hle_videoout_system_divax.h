// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <optional>
#include <span>

namespace divaft {

struct DivaxBufferAttr {
  uint32_t pixel_format, tiling_mode;
  int32_t aspect_ratio;
  uint32_t width, height, pitch_in_pixel, option;
};

struct DivaxCommandPair {
  uint64_t draw_address, constant_address;
  uint32_t draw_dwords, constant_dwords;
};

// 宿主后端须覆盖 HleWire 的使用期。回调同步串行、不得重入图形 HLE；
// 不得保留 span，异步后端须自行拷贝/管理 guest 内存与提交和显示的完成顺序。
class DivaxVideoBackend {
 public:
  virtual ~DivaxVideoBackend() = default;
  virtual bool Open(uint32_t width, uint32_t height) = 0;
  virtual void Close() = 0;
  virtual void RegisterBuffers(uint32_t group, uint32_t start,
                               std::span<const uint64_t> addresses,
                               const DivaxBufferAttr& attr) = 0;
  virtual void UnregisterBuffers(uint32_t group) = 0;
  virtual void Flip(int32_t index, int32_t mode, int64_t arg) = 0;
  virtual void SetGamma(float) {}
  // 地址是 guest 地址，HLE 只转交命令描述符，不解引用或解释 PM4。
  // 返回 false 表示本批未接受，不应执行后续翻页。
  virtual bool Submit(std::span<const DivaxCommandPair> commands,
                      std::optional<uint32_t> workload) = 0;
  virtual void SubmitDone() = 0;
};

// 注册 VideoOut (16) 和 GnmDriver 基础提交 (6)，两者共享此 HleWire 的端口状态。
// 无后端时支持 VideoOut 状态模拟；GnmDriver 提交显式返回不可用。
size_t RegisterGraphicsDivaxHle(HleWire& wire, DivaxVideoBackend* backend = nullptr);
size_t RegisterSystemServiceDivaxHle(HleWire& wire);

// 由宿主注入系统事件。参数最多 8192 字节；最多保留 256 条待取事件。
void DivaxPushSystemServiceEvent(int32_t event_type, const void* param, uint32_t param_size);

// ── GnmDriver 与 VideoOut 共享端口状态的桥 ───────────────────────────────────
// sceGnmRequestFlipAndSubmitDone 要先提交命令再翻页，这两步分属 GnmDriver 与
// VideoOut 两个库。RegisterGraphicsDivaxHle 把端口状态登记到这里，GnmDriver 侧
// 通过下面三个函数操作同一份状态（同一进程只有一个游戏，单实例足够）。
bool DivaxGraphicsAvailable();
bool DivaxGraphicsSubmitDone();
bool DivaxGraphicsSubmitAndFlip(int32_t handle, int32_t index, int32_t mode, int64_t arg);
// 诊断：累计翻页次数与提交次数（无后端时也能观察游戏节奏）。
uint64_t DivaxGraphicsFlipCount();

}  // namespace divaft
