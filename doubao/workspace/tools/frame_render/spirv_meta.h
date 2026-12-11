// divaft — 极简 SPIR-V 元信息解析（仅取渲染管线所需）。
//
// 只解析与本项目相关的少量指令：入口点、变量、装饰、指针/图像/采样器类型。
// 目的是从真实游戏 shader 的 SPIR-V 自动推导出：
//   - 描述符布局（set/binding/类型：采样图像、采样器、组合图像采样器、存储缓冲）
//   - 顶点输入 / 片元输出 的 location 集合
//   - push constant 字节大小
// 这样渲染器不需要为每个 shader 手写布局，能直接吃 11,454 个真实产物。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace divaft {

enum class DescKind { SampledImage, Sampler, CombinedImageSampler, StorageBuffer, Other };

struct DescBinding {
  uint32_t set = 0;
  uint32_t binding = 0;
  DescKind kind = DescKind::Other;
  std::string name;
};

struct SpirvMeta {
  bool ok = false;
  std::string error;
  uint32_t execution_model = 0;   // 0=Vertex 4=Fragment 5=Compute
  std::vector<DescBinding> descriptors;
  std::set<uint32_t> input_locations;   // 非 BuiltIn 的 Input location
  std::set<uint32_t> output_locations;  // 非 BuiltIn 的 Output location
  uint32_t push_constant_bytes = 0;
  uint32_t num_inputs = 0;
  uint32_t num_outputs = 0;
};

// 解析 .spv 文件（失败时 ok=false，error 说明原因）。
SpirvMeta ParseSpirvFile(const char* path);
// 从内存解析（words 为 SPIR-V 字节，长度须为 4 的倍数）。
SpirvMeta ParseSpirv(const uint32_t* words, size_t word_count);

const char* DescKindName(DescKind k);

}  // namespace divaft
