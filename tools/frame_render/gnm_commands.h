// divax-port — 由 GNM 驱动 HLE 的调用序列构造一帧的 Vulkan 命令
//
// 这条路径和游戏自己走的一样：调用 sceGnm* 把 PM4 包写进 DCB，
// 再把 DCB 解析成 GfxIR、翻译成结构化 VkCommand，最后交给 vkCmd* 分派器执行。
//
// 边界（必须明说）：真实后端会由 SetVsShader/SetPsShader350 里的着色器地址去
// pipeline cache 取 VkPipeline；离线工具里没有 GNM 的 pipeline 对象，所以
// 管线绑定与 push constant 由本文件显式补上，其余（绘制/寄存器/状态）全部来自 DCB。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/divax_vulkan_cmd.h"

#include <cstdint>
#include <string>

// 用 HLE 的 GNM 入口构造 DCB 并翻译成 Vulkan 命令流。
// contract: data/contract_divax.tsv 路径；pipeline_key: 已创建管线在分派器里的符号键；
// push: AuxData（64 字节）；dcb_out: 非空时把 DCB 原始字节写到该路径，便于复核。
bool BuildGnmFrameCommands(const std::string& contract, uint32_t width, uint32_t height,
                           uint64_t pipeline_key, const std::vector<uint8_t>& push,
                           divaft::VulkanCommandBuffer& out, const std::string& dcb_out,
                           std::string* err);
