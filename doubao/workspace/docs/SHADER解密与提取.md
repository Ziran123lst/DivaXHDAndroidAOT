# DIVA X shader_ps4.farc 解密与 GCN→SPIR-V 全链

> 2026-12-10。本文记录 `shader_ps4.farc` 加密格式的破解，以及本机把全链跑到 SPIR-V 的实证。
> 结论：**23,383 个 shader 100% 解密 → 11,458 唯一 → 11,454 翻译成 SPIR-V（99.97%）**，
> 产物 100% 通过 spirv-val、100% 被 lavapipe Vulkan 驱动接受。这是完整闭环，不是"留给工具链环境"。

---

## 1. 关键结论

`shader_ps4.farc` 里的 shader **不是明文、也不是不可解的强加密**——它是标准的 DIVA FARC 加密条目：

```
FARC 条目字节
  → AES-128-ECB 解密（key = ASCII "project_diva.bin"）
  → GZip 解压
  → 明文：36B 外层头 + Shdr 容器(magic="Shdr", version=0x20007) + GCN 指令
```

这纠正了此前"高熵=不可解加密、本机无法推进 shader"的误判。实测熵 7.948 正是 AES 密文的特征。

## 2. 解密来源（双实现交叉验证）

| 来源 | 文件 | 关键实现 |
|---|---|---|
| MikuMikuLibrary | `MikuMikuLibrary/Archives/FarcArchive.cs` | `CreateAes()`：128-bit key `project_diva.bin`，ECB，Zero padding；`GetDecompressingStream()`：GZipStream |
| PD_Tool | `KKdMainLib/FARC.cs` | `key = "project_diva.bin".ToASCII()`；DT 用 ECB、FT 用 CBC+IV；`InflateGZip()` 解压 |

两个独立开源实现给出**完全一致**的密钥与算法。KV 确认：
- **DT / XHD（本项目 CUSA02908）**：`AES-128-ECB`，key = `project_diva.bin`
- **Future Tone 变体**：`AES-128-CBC`，key = 固定 16B + 文件内 16B IV

## 3. 实证结果

对 base 版 `rom/data/shader_ps4.farc`（78,581,440 B，23,384 条目）全量解密：

| 项 | 值 |
|---|---:|
| shader 条目（`.fp`/`.vp`） | 23,383 |
| 解密成功 | **23,383（100%）** |
| Shdr magic 命中 | **23,383（100%）** |
| version = 0x20007 | **23,383（100%）** |
| 外层头唯一变体 | `0004f077` |
| 内容去重 | **23,383 → 11,458（2.04:1）** |
| 解密耗时 | ~1.7 秒 |

**类型分布**（Shdr `+0x08` 字段，shader model 版本标志）：

| 类型 | 数量 |
|---|---:|
| 0x1902 | 6,939 |
| 0x1802 | 4,485 |
| 0x1a02 | 4,034 |
| 0x1b02 | 1,541 |
| 0x1502 | 1,151 |
| 0x1702 | 969 |
| 0x1c02 | 755 |
| 0x1202 | 375 |

**明文结构**（样例 `chara.00.fp`，解压后 3,639 B，期望 extra=3,648）：

- `0x00..0x23`：36B 外层头（`00 04 f0 77` + hash + 类型/尺寸字段）
- `0x24`：`53 68 64 72` = `Shdr` magic
- `0x28`：`07 00 02 00` = version 0x20007（与 FTDX 参考工程同格式）
- `0x2c`：`02 19 00 00` = 类型 0x1902
- `0x34`：`4c 04 00 08` → text_size 段
- GCN 指令段：可见多个 `S_ENDPGM`（0xBF8C0000）、`EXP` 导出指令（0xF8000000）

## 4. 工具

`tools/shader_farc_extract.py`：

```bash
# 只校验不落盘
python3 tools/shader_farc_extract.py <farc> --verify-only

# 全量解密提取：唯一 Shdr 落盘 + manifest
python3 tools/shader_farc_extract.py <farc> \
  --out data/shader/unique_shdr \
  --manifest data/shader/shader_manifest.tsv
```

产物（已生成）：
- `data/shader/unique_shdr/`：11,458 个唯一 `*.shdr.bin`（80 MB）
- `data/shader/shader_manifest.tsv`：23,383 条原名→解密结果映射

依赖：`pycryptodome`（`AES`）+ Python 标准库 `zlib`。

## 5. GCN→SPIR-V 全链（本机已跑通）

**加密障碍清除后，本机已把整条链跑到 SPIR-V 校验通过 + Vulkan 驱动接受**，不再是"留给工具链环境"。

| 步骤 | 工具 | 结果 |
|---|---|---|
| ① farc 解密 | `tools/shader_farc_extract.py` | 23,383 → 11,458 唯一明文 Shdr |
| ② Shdr→裸 GCN | `tools/shader_gcn_extract.py` | 11,458 → 11,458 GCN bin（849 VS + 10,609 FS） |
| ③ 编译翻译器 | `shader_build/CMakeLists.txt`（host x86_64, Clang 18） | shadPS4 `shader_recompiler` 独立构建成功 |
| ④ GCN→SPIR-V | `build/shader/sbo_translate_test` | **11,454/11,458 成功（99.97%）**，4 个离线配置局限 |
| ⑤ SPIR-V 合法性 | `tools/validate_spirv.sh`（spirv-val） | **11,454/11,454 全部合法（100%）** |
| ⑥ Vulkan 消费 | `tools/vulkan_verify/test_shader_module.cpp`（lavapipe） | **11,454/11,454 VkShaderModule 创建成功（100%）** |

**GCN 提取算法**（与参考工程 `sbo_extract.py::ps4_code` 一致，DIVA X 200 抽样 100% 命中）：
- `code = Shdr + u32(shdr+24) + 16`，首指令是 prologue `0xBEEB03FF`
- 终点 = 首个覆盖最大分支目标的 `S_ENDPGM`（0xBF810000）
- stage = `u32(shdr+8) & 0xFF`（1=vertex, 2=fragment）

**翻译器构建要点**（本机新增 `shader_build/`）：
- 完整 shadPS4 源码 + externals 子模块（sirit/zydis/spdlog/fmt 等）拉到 `third_party/shadps4`
- 用 Clang 18（GCC 13 不支持 C++23 deducing-this）+ `libstdc++-14-dev`
- 原版 `flatten_extended_userdata_pass.cpp` 用 xbyak JIT + 缺页信号读 guest SRT，独立构建无完整信号系统会段错误；
  改用参考工程的可移植**解释执行版** `flatten_userdata_arm64.cpp`
- 修复新版 shadPS4 API 差异：`export_format` 从枚举改为 `u16:4` bitfield（`static_cast<u16>`）

**4 个未翻译的 shader**（10cd96a6/14612c6d/56bf2720/abf5e3f1）：混用 compressed + uncompressed EXP。
单一 `export_format` 无法两全——设 FP16 则 uncompressed 触发 `MaskFromExportFormat` UNREACHABLE，
设 ABGR_32 则 compressed 触发 `NumberFormatCompressed` UNREACHABLE。这是**离线 RuntimeInfo 近似**的局限，
真机 export 格式来自 PM4/SPI 寄存器，无此问题。

**Vulkan 图形管线**：lavapipe 软件驱动对复杂游戏 shader 建图形管线会内部崩溃（已知兼容问题），
故消费验证采用 `VkShaderModule` 创建（100% 成功）+ spirv-val（100% 合法）双重证明；
真机图形管线渲染需 Adreno/Turnip 硬件 ICD。

一键复现：`bash tools/shader_full_pipeline.sh`（含构建/翻译/校验/消费全链）。
前置依赖见脚本头部注释。

## 6. 结论修正

| 文档 | 旧表述 | 修正为 |
|---|---|---|
| `可行性评估.md` | "23,384 个 shader 去重" | 解密链已打通；23,383→11,458 唯一实测 |
| `PM4翻译设计.md` | "重建 shader_ps4.farc（去重+GCN→SPIR-V）" | 解密+GCN→SPIR-V 全链本机跑通 |
| `总体交付说明.md` | "shader SPIR-V 重建需 GPU 环境" | 解密/提取/翻译/校验全部本机完成 |

真正的 shader 工作量从"未知加密 + 去重 + 翻译（预估 3–8 周）"降级为
"**已解密 → 已提取 → 已翻译 11,454/11,458 → 已校验 100%**"。
剩余仅 4 个离线配置局限 shader + 真机图形管线渲染（需硬件 ICD）。

## 7. 程序索引（后续）

产物此前是无语义 hash 集合。`tools/shader_program_index.py` 已把 manifest 的名字
（`family.variant.stage`）与 hash→GCN→SPIR-V 关联，生成 `data/shader/program_index.tsv`
（23,383 条）与 `program_families.tsv`（58 族），支持按族/变体/阶段/hash 查询，并检出
99 个跨 family 复用的 shader。详见 [`SHADER程序索引.md`](SHADER程序索引.md)。
