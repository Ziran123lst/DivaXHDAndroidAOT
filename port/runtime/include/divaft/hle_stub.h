// divax-port — 记录型占位（recorded stub）
//
// 有些导入的语义要么依赖尚未接入的子系统（GPU 后端、摄像头、VR 硬件），要么根本
// 反查不到名字。对它们最坏的做法是"假装成功且不留痕迹"：游戏会继续跑，出问题时
// 完全无从定位。
//
// 这里提供统一的记录型占位：ABI 正确、返回调用方给的固定值，但
//   1) 累计调用次数（可按 NID 查询，用于首跑定位"游戏到底用了什么"）；
//   2) 首次调用打印一行日志（默认开启，可用 DivaxStubSetLogging 关掉）。
//
// 报告里"记录型"和"真实实现"必须分开统计，不能混为一谈。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstdint>
#include <string>
#include <vector>

namespace divaft {

// 生成一个记录型占位。name 用于日志与统计（建议传真实函数名）。
HleFn RecordedStub(const char* name, uint64_t ret = 0);

// 带输出的占位：把参数个数与前 4 个参数打进日志，便于核对 ABI。
HleFn RecordedStubTrace(const char* name, uint64_t ret = 0);

struct DivaxStubStat {
  std::string name;
  uint64_t calls = 0;
};

// 按调用次数降序返回统计快照。
std::vector<DivaxStubStat> DivaxStubStats();

// 关闭/开启首次调用日志（默认开启）。返回之前的开关状态。
bool DivaxStubSetLogging(bool on);

// 清空统计（测试用）。
void DivaxStubReset();

}  // namespace divaft
