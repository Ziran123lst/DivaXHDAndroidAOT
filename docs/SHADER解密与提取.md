# DIVA X shader_ps4.farc 解密与提取

> 2026-12-10。本文记录 `shader_ps4.farc` 加密格式的破解过程与实证结果。
> 结论：**23,383 个 shader 已 100% 解密还原为明文 `Shdr` 容器**（GCN 指令），
> 去重后 11,458 个唯一 shader，可直接对接 shadPS4 的 GCN→SPIR-V 翻译器。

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

## 5. 与 GCN→SPIR-V 翻译器的对接

参考工程 `sbo_translate_test.cpp` 的输入是**纯 GCN 指令流**（`*.gcn.bin`），由 shadPS4 的
`shader_recompiler` 翻译成 SPIR-V。本工具产出的明文 `Shdr` 与 FTDX 的 `Shdr` 同格式（version 0x20007），
因此对接路径清晰：

1. **提取 GCN 代码段**：按 `Shdr` 头部的 text_size/offset 字段切出指令区，生成 `*.gcn.bin`。
2. **批量翻译**：用 `sbo_translate_test` 的处理逻辑（VS fetch shader 合成、FS 插值离线配置、
   fp16 压缩导出自适应、子进程隔离）逐 shader 翻译。
3. **真机替换 RuntimeInfo**：插值/导出格式/fetch 布局离线为近似值，真机由 PM4/SPI 寄存器填充。

**本机边界**：本机无完整 shadPS4 `shader_recompiler` 源码树（`/workspace/shadps4` 仅 HLE 层）、
无 NDK、无 spirv-val/glslang，无法在本机完成 GCN→SPIR-V 的实际翻译与校验。
但**加密障碍已完全清除**，解密产物可直接交给有工具链的环境（参考工程 CI 已有
`shader-recompiler.yml` 流程）批量转换。

## 6. 结论修正

| 文档 | 旧表述 | 修正为 |
|---|---|---|
| `可行性评估.md` | "23,384 个 shader 去重" | 解密链已打通；23,383→11,458 唯一实测 |
| `PM4翻译设计.md` | "重建 shader_ps4.farc（去重+GCN→SPIR-V）" | 解密提取已实现，剩余 GCN→SPIR-V 需工具链环境 |
| `总体交付说明.md` | "shader SPIR-V 重建需 GPU 环境" | 前置的解密/提取已本机完成 |

真正的 shader 工作量从"未知加密 + 去重 + 翻译"降级为"**已解密 → 提取 GCN 段 → 批量翻译（需工具链）**"。
