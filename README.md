# divax-port — 《初音未來 -Project DIVA- X HD》(CUSA02908) 移植工作区

参照 [`Ziran123lst/divaft-aot`](https://github.com/Ziran123lst/divaft-aot)
（DIVA/FTDX CUSA08053 → Android/ARM64 原生 AOT 移植）建立的移植骨架。

**当前状态：P0–P4 完成，640 个 HLE 绑定（606 契约 + 34 gap）、缺口 0；P5 已补 PM4 解析、运行时装配（bootstrap）、eboot 加载器与重定位应用、契约遗漏补漏（34 gap），真实 GPU/APK 出画面待做。** DIVA X 的 AOT 已产出 ARM64 共享库
`libbbaot.so`（29.3 MB，27,639 函数，零 lift 失败），不随本仓库分发。646 个导入中已识别 565 个名称，
可通过 `HleWire::LoadContract` 加载 `data/contract_divax.tsv`。

HLE 覆盖契约中全部非 bundled 导入：646 − 40 = **606 个绑定，缺口 0**；另补 34 个契约遗漏的 eboot 实际导入 NID（gap），共 **640 个绑定**。
其中 libc/kernel/posix/Fios/RTC/存档是完整语义；Gnm/VideoOut 有真实校验与提交/翻页桥，
但**没有 PM4 翻译和真实 GPU 后端，也未验证 APK 出画面**；音频输出静音、编解码只解析头部、
对话框与外设按"取消/未连接"降级、42 个未知 NID 走记录型占位。
AOT 宿主桩编组层（`divax_host_trap.cpp`）把 guest 寄存器/栈/XMM 参数编组成 HLE 调用，
并按 ABI 弹出返回地址——这是这些绑定能真正被 AOT 代码调到的前提。
本机验证：`make -C port/runtime test`（16 套测试 / 1035 项断言，默认与 ASan+UBSan 构建均通过；
需同级 `divaft-aot` 参考工程）。

两个关键修正：
1. PS4 NID 全局稳定（359 个同名函数中 349 个 NID 相同），10 个例外是参考工程自造。
2. **参考工程 643 条契约里只有 170 个真有实现**，DIVA X 真正可复用只有 123 个（非 359）。

剩余：P5 真实 GPU 后端与 AOT 联调 / P6 音视频 / P7 性能。

→ [`docs/移植报告.md`](docs/移植报告.md)（完整结论、架构、验证与风险）★
→ [`docs/移植进度.md`](docs/移植进度.md)（含复现命令与实测统计）

先读 → [`docs/可行性评估.md`](docs/可行性评估.md)

---

## 目录

```
divax-port/
├── docs/
│   ├── 可行性评估.md              结论、复用边界、路线图、风险（先读这个）
│   ├── 移植进度.md                阶段状态、复现命令、实测统计
│   ├── HLE缺口报告.md             按库的复用/缺口统计
│   └── HLE实现清单.md             646 个导入的完整函数清单（P4 TODO）★
├── tools/
│   ├── analyze_pkg.py             PS4 PKG 结构/元数据/加密状态分析（已验证）
│   ├── farc_list.py               SEGA FARC 容器解析（已验证：99% 覆盖）★
│   ├── ps4_elf_imports.py         PS4 ELF/SELF 导入 NID + 库名还原（已验证：646 条/45 库）★
│   ├── build_nid_dict.py         从 shadPS4 源码提取 NID→函数名字典（4304 条）★
│   ├── gen_hle_manifest.py       生成 HLE 实现清单
│   ├── gen_divax_contract.py     生成对接 HleWire 的 DIVA X 契约 ★
│   ├── scan_eboot_imports.py      早期的通用 ELF 符号扫描器（已被上面取代）
│   └── diff_contract.py          与参考工程 HLE 契约做差集 → TODO 列表（已验证）
├── scripts/
│   └── fetch-deps.sh              拉取 bb-recomp / 运行时引擎 / shadPS4 / FEX
└── data/
    ├── ref_contract_CUSA08053.tsv  参考工程 643 条 HLE 契约（复用基线）
    ├── nid_dict_shadps4.tsv        shadPS4 4304 条 NID→函数名（社区字典）
    └── contract_divax.tsv          DIVA X 646 条契约，可对接 HleWire ★
└── port/runtime/                   ★ 可编译 HLE 模块（606 个绑定）
    ├── include/divaft/
    │   ├── hle_common.h            指针安全读写 / 错误码 / 注册助手
    │   ├── hle_*_divax.h           17 个模块头文件
    │   ├── divax_host_trap.h       AOT 宿主陷阱 ABI
    │   └── divax_guest_call.h      guest 回调注入
    ├── hle_posix_divax.cpp         23       hle_rtc_sysmodule_divax.cpp   10
    ├── hle_pad_userservice_divax.cpp 10     hle_videoout_system_divax.cpp 26
    ├── hle_fios_divax.cpp          22       hle_kernel_divax.cpp          49
    ├── hle_libc_divax.cpp          112      hle_gnm_divax.cpp             100
    ├── hle_storage_divax.cpp       42       hle_np_divax.cpp              50
    ├── hle_audio_divax.cpp         26       hle_codec_divax.cpp           27
    ├── hle_ui_divax.cpp            20       hle_vr_divax.cpp              47
    ├── hle_unknown_divax.cpp       42       hle_stub.cpp                  记录型占位
    ├── hle_eboot_gap_divax.cpp     34       契约遗漏的 eboot 导入（记录型）
    ├── divax_host_trap.cpp         AOT 宿主桩编组（寄存器/栈/XMM → HLE）
    ├── divax_guest_call.cpp        guest 回调桥
    ├── hle_divax_all.cpp           统一注册入口
    ├── divax_pm4.cpp / *_backend.h PM4 命令流解析 + 后端装饰器
    ├── divax_loader.cpp/h              SELF/ELF 加载（导入/导出/重定位，实测真实 eboot）
    ├── divax_bootstrap.cpp/h          运行时装配（契约→640 HLE→陷阱→PM4 后端）
    ├── test_hle_*.cpp / test_divax_pm4.cpp / test_divax_bootstrap.cpp / test_divax_loader.cpp  16 套（1035 项断言）
    └── Makefile                    make test 本机验证（含覆盖率闸门）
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

## 已验证的事实

1. **CUSA02908 = 《初音未來 -Project DIVA- X HD》**，SEGA（HP0177），2018 年数字版，
   基础包要求系统 3.00，补丁要求 3.70。与参考工程的 CUSA08053（Future Tone DX）是两款不同游戏、不同引擎。
2. **PKG 是未加密 FPKG**，已用 ShadPs4Plus-PkgExtractor 完整解包（本体 8.4 GB / 10,133 文件）——
   早期「正文加密无法提取」的判断是错的，早已推翻。
3. **着色器容器是 farc 不是 sbo**，且规模 23,384 个（参考工程只有 262 个）。
4. **直接用 `sha1(name)` 无法匹配本项目契约**；实际导入解析使用项目所附的名称字典。
5. **符号库名藏在动态标签里**：格式 `<NID>#<lib_key>#<mod_key>`，需 `encode_id()` 还原，
   修复前 287 个 NID 误判为「未知库」，修复后降到 0。

## 边界声明

- 不含任何游戏文件、密钥或解密工具。移植需用户自备**已解密**的正版 dump。
- 参考工程引擎为 GPL-2.0 / GPL-3.0，派生作品需遵循同等许可。
- 游戏版权归 SEGA / Crypton Future Media 所有。
