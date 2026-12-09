# divax-port — 《初音未來 -Project DIVA- X HD》(CUSA02908) 移植工作区

参照 [`Ziran123lst/divaft-aot`](https://github.com/Ziran123lst/divaft-aot)
（DIVA/FTDX CUSA08053 → Android/ARM64 原生 AOT 移植）建立的移植骨架。

**当前状态：P0 / P1 / P2 / P3 已完成。** 已用 AOT 静态重编译产出 DIVA X 的
**ARM64 native code**（`libbbaot.so`，29.3 MB，27,639 函数，零 lift 失败），
并提取出 646 个导入 NID、生成 HLE 缺口报告。剩余 P4–P7（HLE / 运行时 / 图形 / 音频 / 性能）。

→ [`docs/移植进度.md`](docs/移植进度.md)（含复现命令与实测统计）

先读 → [`docs/可行性评估.md`](docs/可行性评估.md)

---

## 目录

```
divax-port/
├── docs/
│   └── 可行性评估.md              结论、复用边界、路线图、风险（先读这个）
├── tools/
│   ├── analyze_pkg.py             PS4 PKG 结构/元数据/加密状态分析（已验证）
│   ├── farc_list.py               SEGA FARC 容器解析（已验证：99% 覆盖）★
│   ├── ps4_elf_imports.py         PS4 ELF/SELF 导入 NID 提取（已验证：646 条）★
│   ├── scan_eboot_imports.py      早期的通用 ELF 符号扫描器（已被上面取代）
│   └── diff_contract.py           与参考工程 HLE 契约做差集 → TODO 列表（已验证）
├── scripts/
│   └── fetch-deps.sh              拉取 bb-recomp / 运行时引擎 / shadPS4 / FEX
└── data/
    └── ref_contract_CUSA08053.tsv 参考工程 643 条 HLE 契约（复用基线）
```

## 快速开始

```bash
# 看清 PKG（已验证：能在加密零售包上跑出 TITLE / CONTENT_ID / PlayGo 分块）
python3 tools/analyze_pkg.py "CUSA02908-本体1.00中文.pkg"

# 拉源码
bash scripts/fetch-deps.sh ~/divax-work

# 拿到解密 eboot 之后：
python3 tools/scan_eboot_imports.py eboot.bin --dump-raw 32      # 先看符号格式
python3 tools/scan_eboot_imports.py eboot.bin --out imports.tsv
python3 tools/diff_contract.py imports.tsv data/ref_contract_CUSA08053.tsv --out 缺口报告.md
```

## 技术路线（与参考工程一致）

```
eboot.bin (x86-64)
   │ bb-recomp：FEXCore → FEX IR → LLVM IR → AArch64 .so
   ▼
libbbaot.so + boot-linked.bin        ← 静态重编译，零运行时 JIT
   │
运行时引擎（Bloodborne-Android）：HLE 系统库 + shadPS4 图形核心
   ▼
Turnip Vulkan → Adreno
```

## 已解包（2026-12-09）

```
/workspace/ext/base/CUSA02908/          本体 v1.00   10,133 文件 / 8.4 GB
/workspace/ext/patch/CUSA02908-patch/   补丁 v1.02      185 文件 / 664 MB
```

| 内容 | 说明 |
|---|---|
| `eboot.bin` | 本体 8.6 MB / 补丁 10.2 MB，SELF（`4F153D1D`），内含 ELF64，无节表 |
| `sce_module/` | `libc.prx` 973K · `libSceFios2.prx` 433K（可离线链接） |
| `rom/data/` | 7.5 GB，7,399 个 `.farc` |
| `rom/data/shader_ps4.farc` | 75 MB，**23,384** 个 shader（21,347 fp / 2,036 vp） |
| `rom/movie/opening.avc` | 162 MB，走 `libSceVideodec2` |

依赖库 **48 个**，与参考工程重叠 28 个，**20 个需新建 HLE 模块**（Videodec2、PSVR 全套、Move、Camera、PlayGo…）。

## 已验证的三条事实

1. **CUSA02908 = 《初音未來 -Project DIVA- X HD》**，SEGA（HP0177），2018 年数字版，
   基础包要求系统 3.00，补丁要求 3.70。与参考工程的 CUSA08053（Future Tone DX）是两款不同游戏、不同引擎。
2. **正文加密**：param.sfo 明文可读，eboot 与资产在加密 PFS 内，无法提取。
3. **着色器容器是 farc 不是 sbo**，且规模 23,384 个（参考工程只有 262 个）。
4. **PS4 NID 不可由函数名推导**：对参考工程 643 条契约实测，`sha1(name)` 各种变体命中率 **0/643**。
   NID 是索尼构建时分配的随机值，必须依赖字典 —— 这决定了 HLE 工作无法自动化生成。

## 边界声明

- 不含任何游戏文件、密钥或解密工具。移植需用户自备**已解密**的正版 dump。
- 参考工程引擎为 GPL-2.0 / GPL-3.0，派生作品需遵循同等许可。
- 游戏版权归 SEGA / Crypton Future Media 所有。
