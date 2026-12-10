# GNM 驱动：从「记录型占位」到真实 PM4 发射

本文记录图形驱动层的最后一块拼图：**`libSceGnmDriver` 的 39 个绘制/分发/状态函数不再是
只记录调用的空壳，而是按实机包头布局把 PM4 包真实写进 guest 的 DCB**，并由已有的
`PM4 → GfxIR → VkCommand → vkCmd*` 链一路走到真实 Vulkan 出像素。

产物：`data/frame_render/gnm_frame.png`（512×512，绘制命令来自驱动写的 PM4 包）、
`data/frame_render/gnm_frame.dcb`（驱动实际写出的 108 dwords 命令缓冲）。

![GNM 驱动出的帧](../data/frame_render/gnm_frame.png)

---

## 1. 结论

| 项 | 之前 | 现在 |
|---|---|---|
| 绘制/分发/状态函数 | 39 个"记录型占位"，**一个包都不写** | 39 个真实发射，按实机布局写 Type-3 包 |
| 默认硬件状态 | 无 | 实机抓包序列（350/Neo、上下文、计算三套，共 1252 dwords） |
| DCB → 后端 | 只能吃外部构造的包 | 驱动自己写的包就能被 `ParsePm4` 解析并被后端消费 |
| 一帧的驱动链 | 手工构造 `BindPipeline/Draw` | `sceGnm*` 调用 → PM4 → GfxIR → VkCommand → `vkCmd*` |
| 验证 | — | `test_divax_gnm_pm4` 84 项断言；`build_and_run_gnm.sh` 出图 |

渲染实测（lavapipe，512×512）：

```text
[gnm] DCB 108 dwords：PM4 包=24 绘制=1 寄存器写=23 → IR 1 条 → VkCmd 3 条
[dispatch] emitted=3 skipped=0
[frame] 512x512 非清屏像素=262144 (100.0%) 唯一颜色=2747
FRAME_RENDER_PASS
```

唯一颜色数 2747 与手工构造命令的 `sprite` 趟完全一致——说明**换成驱动写包后像素没有变**，
即发射出来的包语义正确，而不是"写了个能跑但内容不对的包"。

---

## 2. 为什么这一层非补不可

之前的 `hle_gnm_divax.cpp` 里 39 个函数是 `RecordedStub`：只把调用名记进统计表。
当时的理由是"没有 PM4 后端时，写错包比不写更糟"。但后端其实已经就位：

```text
divax_pm4.h       PM4 解析（Type-0/3、40+ opcode）
divax_gfx_ir.h    PM4 → 后端无关 IR（绘制/分发/屏障/状态跟踪）
divax_vulkan_cmd  IR → 结构化 VkCommand（含 AGM/IPC 线格式）
tools/vulkan_verify/vulkan_cmd_dispatch.cpp  VkCommand → 真实 vkCmd*
```

缺的正是**包的生产者**：游戏调 `sceGnmDrawIndexAuto` 时，得有人往 DCB 里写那 3 个 dword。
所以这一层不是"再写一个抽象"，而是把已有的四层链路接上电源。

---

## 3. 发射了什么

### 3.1 包发射器（`divax_pm4_emit.h/.cpp`）

按 AMD Liverpool（GFX8/9）Type-3 包头布局写包，与解析器严格互逆：

```text
bit31:30 = 3 | bit29:16 = body_dwords−1 | bit15:8 = opcode | bit1 = compute | bit0 = predicated
```

| 方法 | 包 | body 布局 |
|---|---|---|
| `DrawIndexAuto` | IT_DRAW_INDEX_AUTO | `[index_count, flags\|2]` |
| `DrawIndex2` | IT_DRAW_INDEX_2 | `[max_size, base_lo, base_hi, index_count, initiator]` |
| `DrawIndexOffset2` | IT_DRAW_INDEX_OFFSET_2 | `[max_size, index_offset, index_count, flags]` |
| `DrawIndexIndirect` / `Multi` | IT_DRAW_INDEX_INDIRECT(_MULTI) | `[data_offset, vs_sgpr, inst_sgpr, (max_count, stride,) flags]` |
| `DrawIndirect` / `Multi` | IT_DRAW_INDIRECT(_MULTI) | 同上（flags 带 auto-index 位） |
| `DispatchDirect` | IT_DISPATCH_DIRECT | `[x, y, z, (flags&0x18)\|1]`，shader_type=1 |
| `DispatchIndirect` | IT_DISPATCH_INDIRECT | `[data_offset, (flags&0x18)\|1]` |
| `DispatchIndirectMec` | MEC 原始包 | `0xC0021602 \| modifier` + 地址 + `0xC0021000` |
| `SetShReg` / `SetContextReg` / `SetUconfigReg` | IT_SET_*_REG | `[reg_offset_dw, values…]` |
| `Nop` / `NopTagged` | IT_NOP | 全 0 / 带标记 DWORD |

所有写入都有边界检查：容量不足时置 `overflowed` 并**一个 dword 都不写**，HLE 据此返回 −1。
这一点有专门断言（缓冲内容保持 `0xDEADBEEF` 不变）。

### 3.2 驱动入口（`hle_gnm_divax.cpp`）

| 组 | 函数 | 行为 |
|---|---|---|
| 绘制 | `DrawIndex` / `DrawIndexAuto` / `DrawIndexOffset` / `DrawIndexIndirect(Multi)` / `DrawIndirect(Multi)` | 校验 size/对齐/flags 后写包，包尾留 3 dwords NOP（实机同） |
| 计算 | `DispatchDirect` / `DispatchIndirect` / `DispatchIndirectOnMec` | 计算包（shader_type=1） |
| 默认状态 | `DrawInitDefaultHardwareState350` / `DrawInitToDefaultContextState` / `DispatchInitDefaultHardwareState` | 写实机抓包的固定寄存器序列（0x100 / 0x20 / 0x100 dwords） |
| 着色器 | `SetVsShader` / `UpdateVsShader` / `SetPsShader350` / `UpdatePsShader350` / `Set/Update Es/Gs/Hs/Ls` / `SetCsShaderWithModifier` | 把程序地址 + RSRC + 输出格式写进 SH/CONTEXT 寄存器；Update 变体用 NOP 内联寄存器更新 |
| 内嵌着色器 | `SetEmbeddedVsShader` / `SetEmbeddedPsShader` | 只支持 shader id 0（实机亦然），地址写 0 |
| 标记 | `InsertPushMarker` / `InsertSetMarker` / `InsertPushColorMarker` / `InsertPopMarker` | NOP payload 携带标记类型 + 字符串（+ 颜色） |
| 等待翻页 | `InsertWaitFlipDone` | WaitRegMem 轮询 VideoOut 的 buffer label |
| VGT | `SetVgtControl` / `ResetVgtControl` | Neo 走 UCONFIG(0x40000258)，非 Neo 走 CONTEXT(0x2AA) |

参数校验按实机规则保留：`DrawIndex` 的索引地址必须 2 字节对齐、`Set*Shader` 的着色器地址
高 32 位必须为 0、modifier 掩码越界即拒绝、GS ring size 必须在 [4MB, 8MB] 且 1MB 对齐。

**一处有意的放宽**：实机要求 `size` 恰好等于该包的固定长度，这里改为「≥ 所需长度」。
理由是本机测试与宿主后端可能给更宽裕的缓冲；空间不足时仍然拒绝，所以不会写出界。

### 3.3 默认硬件状态序列

`gnm_init_sequences.h` 由 `tools/gen_gnm_init.py` 从参考实现
（`third_party/shadps4/.../gnmdriver_init.h`，与 divaft-aot 的驱动同源）**生成**，不是手抄：

```bash
python3 tools/gen_gnm_init.py     # 12 个序列 / 1252 dwords
```

序列本身就是完整的 PM4 包流（如 `0xc0017600, 0x216, 0xffffffff` = SET_SH_REG），
所以直接按 dword 拷贝，末尾用一条长 NOP 补齐到固定长度——与实机一致。

---

## 4. 顺带修正的两个翻译语义

接上电源后立刻暴露了两处 IR 语义错误，已修正：

| 问题 | 之前 | 现在 |
|---|---|---|
| `IT_DRAW_INDEX_AUTO`（无索引缓冲） | 翻译成 `DrawIndexed`，`index_buffer_address` 为 0 | 翻译成 `Draw`（`vertex_count`），不再伪造索引 |
| `IT_DRAW_INDEX_OFFSET_2` 的 `index_offset` | 丢在 `Pair64(p)` 里（和 max_size 挤在一起） | 作为 `first_index` 带出，索引基址取此前 `IndexBase` 状态 |
| `NumInstances` / `IndexType` / `IndexBase` 包 | 值被丢弃（解析成 Nop 不带参） | 解析带出值，IR 状态跟踪消费（实例数真正传到 `vkCmdDraw`) |

这三点都由 `test_divax_gnm_pm4` 的「HLE 序列 → PM4 → GfxIR → VkCommand」一节断言：
`NumInstances=3` 的包 + `DrawIndexAuto(120)` 最终变成 `VkCmd::Draw{vertex_count=120, instance_count=3}`。

---

## 5. 一帧是怎么出来的

```text
sceGnmDrawInitToDefaultContextState(dcb, 0x20)   → 实机上下文序列
sceGnmSetVsShader(dcb+0x20, 29, vs_regs, 0)      → 2×SET_SH_REG + 3×SET_CONTEXT_REG + NOP
sceGnmSetPsShader350(dcb+0x3D, 40, ps_regs)      → 2×SET_SH_REG + 6×SET_CONTEXT_REG + NOP
sceGnmDrawIndexAuto(dcb+0x65, 7, 3, 0)           → IT_DRAW_INDEX_AUTO + NOP
        │
        ├─ ParsePm4            → 24 个包、1 条绘制、23 次寄存器写
        ├─ Pm4ToGfxIr          → 1 条 Draw（另有寄存器/状态物化）
        └─ GfxIrToVulkan       → 3 条 VkCommand（BindPipeline 由离线工具补）
                 │
                 └─ VulkanCommandDispatcher → vkCmdBindPipeline / vkCmdPushConstants / vkCmdDraw
                          → 真实片元 shader（sprite.1000.fp）+ lavapipe → 512×512 像素
```

**真实与补丁的分界**（避免夸大）：

| 环节 | 来源 |
|---|---|
| 绘制/状态/寄存器包 | **驱动 HLE 真实写出**（`sceGnm*` 调用序列） |
| PM4 解析、IR 翻译、VkCommand | 移植链本体（本机可跑） |
| 片元着色器 | 真实游戏 shader（`shader_ps4.farc` → GCN → SPIR-V） |
| 顶点着色器 | 脚手架（真实顶点着色器依赖 GNM user data，离线无数据） |
| 管线绑定 / push constant | 离线工具补：真实后端用着色器地址做 pipeline cache 键，离线没有 GNM pipeline 对象 |
| 纹理 | 程序生成的测试图案（真实纹理需要 TM2/GTF 解码，见下节） |

---

## 6. 边界：距离「游戏自己跑」还差什么

驱动层通了，但"游戏自己跑"仍缺前面几千米：

| 缺口 | 内容 | 本机可行性 |
|---|---|---|
| GNM 资源对象 | `sceGnmCreateShader` / pipeline / sampler / texture 对象注册 | 可写 HLE，需真实调用序列 |
| 常量/用户数据 | `SetShRegistersDirect`、AuxData 的实际内容（MVP、骨骼、材质常量） | 需游戏实际提交的数据 |
| 顶点数据 | V# 描述符（stride/format/base）来自 GNM 用户数据 | 需模型资源 + 运行时常量布局 |
| 纹理 | TM2/GTF 解码 + 平铺/swizzle 还原 | 可离线做，尚未做 |
| guest 执行 | eboot 真正跑起来并提交命令 | 需 AOT 产物 + ARM64 运行时 |

换句话说：**驱动这条线已经从"空壳"接到"能出像素"**，剩下的缺口在资源与 guest 执行侧，
不在命令生产侧。

---

## 7. 复现

```bash
# 单元测试（84 项断言：发射↔解析互逆、HLE 写包、PM4→IR→VkCmd、两包绘制）
cd port/runtime && make test_divax_gnm_pm4 && ./test_divax_gnm_pm4 ../../data/contract_divax.tsv

# 全量测试
cd port/runtime && make test

# 由驱动写包驱动真实 Vulkan 渲染
bash tools/frame_render/build_and_run_gnm.sh

# 重新生成默认硬件状态序列
python3 tools/gen_gnm_init.py
```

依赖：`libvulkan-dev`、`mesa-vulkan-drivers`（lavapipe）、`Pillow`。

---

## 8. 文件

| 文件 | 作用 |
|---|---|
| `port/runtime/include/divaft/divax_pm4_emit.h` / `divax_pm4_emit.cpp` | PM4 包发射器（带边界检查） |
| `port/runtime/include/divaft/gnm_init_sequences.h` | 实机默认状态序列（生成物） |
| `tools/gen_gnm_init.py` | 从参考实现生成上述序列 |
| `port/runtime/hle_gnm_divax.cpp` | 39 个驱动入口的真实发射实现 |
| `port/runtime/divax_pm4.cpp` | 解析器补：NumInstances/IndexType/IndexBase 带值、Offset2 的 index_offset |
| `port/runtime/divax_gfx_ir.cpp` | IR 补：auto-index → Draw、first_index、状态包消费 |
| `port/runtime/test_divax_gnm_pm4.cpp` | 84 项断言 |
| `tools/frame_render/gnm_commands.h/.cpp` | 驱动 → DCB → VkCommand 的离线封装 |
| `tools/frame_render/build_and_run_gnm.sh` | 一键：编译 + 出帧 + 出图 |
| `data/frame_render/gnm_frame.dcb` / `gnm_frame.png` | 驱动写出的 DCB 与渲出的帧 |
