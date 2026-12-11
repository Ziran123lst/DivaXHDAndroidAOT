# PM4 → Vulkan/AGM 翻译设计

> 目标：把 GnmDriver 提交的 PM4 命令缓冲，翻译成后端可消费的图形命令。
> 状态：**本机可闭环验证的翻译链已实现**（2026-12-10），真正的 `vkCmd*` 分派留给有 GPU/ICD 的环境。

## 为什么分三层

本机没有 Vulkan headers、没有 ICD、没有 GPU，无法真跑 `vkCmd*`。参考工程的
`vulkan_video_backend.cpp` 虽有 952 行真实 Vulkan 实现，但只能在有 lavapipe/SwiftShader
的环境验证。因此把「翻译」与「分派」解耦：

```
PM4 DWORD 流
  │  ParsePm4            已有，divax_pm4.cpp
  ▼
Pm4CommandList          （厂商相关：IT opcode、寄存器偏移、GPU 地址）
  │  Pm4ToGfxIr         新增，divax_gfx_ir.cpp
  ▼
GfxIrProgram            （后端无关：DrawIndexed/Dispatch/Barrier…，语义明确）
  │  GfxIrToVulkan      新增，divax_vulkan_cmd.cpp
  ▼
VulkanCommandBuffer     （结构化 vkCmd* 调用，仍不依赖 vulkan.h）
  │  SerializeVulkan    新增，同一 cpp
  ▼
AGM/IPC 字节流          （guest→host GPU service 的线格式）
```

好处：每一层都能在本机静态验证；厂商差异集中在 `GfxRegisterMap`；接入真实 Vulkan 时
只需把 `VulkanCommandBuffer` 逐条转成真实 `vkCmd*`，翻译逻辑不动。

## 第一层：PM4 → GfxIR

`GfxIrProgram` 是一组 `GfxIrCommand`，每条有明确的后端无关操作码。映射表：

| PM4 (`Pm4Op`) | GfxIrOp | 参数来源 |
|---|---|---|
| `DrawIndex` | `DrawIndexed` | `index_count`←a；`index_buffer_address`←b；`instance_count`←状态 |
| `DrawIndirect` | `DrawIndexedIndirect` | 参数缓冲地址←a；`draw_count`←b |
| `Dispatch` | `Dispatch` | group_x/y/z←a/b/c |
| `DispatchIndirect` | `DispatchIndirect` | 参数缓冲地址←a |
| `Fence`(EOP/ReleaseMem) | `WriteTimestamp` | event_address←a；value←b |
| `Fence`(EOS) / `Event` | `SetEvent` | event_address←a |
| `Wait` / `Barrier` | `PipelineBarrier` | 保守全命令屏障 |
| `IndirectBuffer` | `Unknown` | 不展开（见边界） |
| `State` / `Nop` | — | 无直接 IR 对应 |

**状态跟踪**：`DrawIndex` 包本身不含实例数与索引格式，它们由之前的 `SetRegisters` 写入。
`GfxStateTracker` 只跟踪翻译必需的少数状态：`num_instances`、`index_type`、`index_base`、
`pipeline_key`、`viewport`、`scissor`。

**寄存器语义表**（`GfxRegisterMap`）把厂商偏移 `(packet_type, reg_base)` 映射到语义标签
（`NumInstances`/`IndexType`/`Viewport0`/`PipelineHandle`…）。默认表用一组**符号化偏移**
仅供本机验证；接入真实 GFX8/9 IP 时按目标寄存器头替换即可，翻译代码不变。这是把
「AMD 寄存器编码」隔离在单一配置点的关键设计。

## 第二层：GfxIR → Vulkan 命令结构

`VulkanCommandBuffer` 里的 `VkCommand` 用与真实 `vkCmd*` 一一对应的字段命名，包含
Vulkan 常量数值子集（`kVkStageAllCommands`、`kVkIndexTypeUint32` 等，取自 Vulkan 1.0 spec），
但不 `#include <vulkan.h>`。

| GfxIrOp | 结构化 Vulkan 命令 |
|---|---|
| `DrawIndexed` | `vkCmdDrawIndexed(count, instances, firstIndex, vertexOffset, firstInstance)` |
| `Draw` | `vkCmdDraw(vertexCount, instances, firstVertex, firstInstance)` |
| `DrawIndexedIndirect` / `DrawIndirect` | `vkCmd*Indirect(buffer, offset, count, stride)` |
| `Dispatch` / `DispatchIndirect` | `vkCmdDispatch*` |
| `BindGraphicsPipeline` / `BindComputePipeline` | `vkCmdBindPipeline(bind_point, pipeline)` |
| `BindIndexBuffer` | `vkCmdBindIndexBuffer(buffer, offset, index_type)` |
| `SetViewport` / `SetScissor` | `vkCmdSetViewport` / `vkCmdSetScissor` |
| `PipelineBarrier` | `vkCmdPipelineBarrier`（IR 阶段/访问位 → Vulkan 位） |
| `WriteTimestamp` / `SetEvent` / `ResetEvent` | 对应 `vkCmd*` |

**阶段/访问位映射**：IR 用 3 位标签（`0x1`=all commands、`0x2`=vertex input、`0x4`=transfer），
`MapStage`/`MapAccess` 转成真实 Vulkan 位（`0x10000`/`0x4`/`0x400` 等）。这样后端无关的
IR 不泄漏 Vulkan 位定义。

## 第三层：AGM/IPC 线格式

`SerializeVulkan`/`DeserializeVulkan` 实现稳定小端线格式：

```
magic('VKCD') | version | count           12 字节头
逐命令： cmd(1) | flags(1) | payload_size(2) | payload
```

每种固定布局命令的 payload 大小在解析端校验，`PushConstants` 为变长。反序列化会拒绝：
空输入、坏 magic、坏版本、截断 payload、未知命令类型、payload 大小不匹配。这条路径对应
Android 上 guest 把 Vulkan 命令序列化交给 host GPU service（AGM）的形态，且能本机
round-trip 验证逐字段一致。

## 边界与真实接入点

| 项 | 当前 | 真实接入需要 |
|---|---|---|
| `vkCmd*` 分派 | **已本机闭环**：`vulkan_cmd_dispatch.cpp` 把 16 种结构化命令 1:1 转成真实 `vkCmd*`，lavapipe 录制+提交+数据回读全过（37 项断言），见 `tools/vulkan_verify/run_cmd_dispatch_test.sh` | 真机接 Adreno/Turnip ICD 与真实 pipeline/buffer 资源映射 |
| 寄存器偏移 | 符号化默认表 | 按目标 GFX8/9 寄存器头填 `GfxRegisterMap` |
| `IndirectBuffer` | 标为 `Unknown`，不展开 | 录制器递归读 guest 内存展开 IB 后再次调用 `Pm4ToGfxIr` |
| `first_index` | 置 0 | 按 index buffer 基址与 index_type 换算偏移 |
| shader SPIR-V | 不涉及 | 全链已本机跑通：23,383→11,458 唯一 Shdr → 11,454 SPIR-V（99.97%），100% spirv-val/Vulkan 通过 |

## 验证

`test_divax_gfx_translate.cpp`（72 项断言）：

- PM4→IR：draw/dispatch 映射、状态跟踪（实例数跨 draw 延续）、寄存器语义物化
  （管线句柄 / 索引格式+基址 / 视口）、事件与屏障映射。
- IR→Vulkan：参数与顺序、阶段/访问位到 Vulkan 常量的映射、索引类型与 bind point。
- AGM 线格式：9 种命令 round-trip 逐字段一致、5 类损坏输入拒绝。
- 集成：`DivaxPm4RecordingBackend` 真实 `Submit` → 解析 → 翻译 → 序列化 → 反序列化。

默认构建 18 套测试全过；ASan+UBSan 18 套全过、无内存错误。

### vkCmd* 真实分派验证（lavapipe，本机新增）

`tools/vulkan_verify/vulkan_cmd_dispatch.cpp/.h` + `test_vulkan_cmd_dispatch.cpp`（37 项断言）：

- 分派器把 `VulkanCommandBuffer` 的 16 种命令 1:1 转成真实 `vkCmd*`；符号句柄
  （pipeline_key / buffer_address / event_address / query_slot）经 `VulkanDispatchResources`
  映射到真实对象，资源缺失则记账跳过而非崩溃。
- 测试建最小 compute + graphics pipeline、render pass / framebuffer、index / indirect /
  copy buffer、event、timestamp query，录制到真实 `VkCommandBuffer` 并 `vkQueueSubmit` + `WaitIdle`。
- 覆盖全部命令：BindPipeline(g/c)、BindIndexBuffer、SetViewport、SetScissor、PushConstants、
  DrawIndexed、Draw、DrawIndexedIndirect、DrawIndirect、Dispatch、DispatchIndirect、
  PipelineBarrier、WriteTimestamp×2、SetEvent、ResetEvent、CopyBuffer（共 18 条实际 `vkCmd*`）。
- 数据回读验证 CopyBuffer 真搬数据；`vkGetQueryPoolResults` 验证 timestamp 已写。
- 真实翻译链产物同样被分派：手工 PM4（drawIndex2 + dispatchDirect）→ `ParsePm4` →
  `Pm4ToGfxIr` → `GfxIrToVulkan` → 分派器，断言 draw(60) / dispatch(8,4,2) 参数一致。
- 一键复现：`bash tools/vulkan_verify/run_cmd_dispatch_test.sh`，输出 `CMD_DISPATCH_DONE`。
- 测试用极小 SPIR-V 由 `tools/vulkan_verify/gen_minimal_spirv.py` 生成并入库内嵌，不依赖游戏 shader。
