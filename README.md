# DIVA X HD (CUSA02908) → Android/ARM64 移植

《初音未来 -Project DIVA- X HD》(CUSA02908, SEGA HP0177) 的 AOT/HLE 原生移植工作区。

本仓库是**自包含的完整移植工程**：包含 ① DIVA X 专用的 HLE 绑定层与静态重编译工具链，
② 一台可在 x86-64 本机加载 `boot-linked.bin`、验证导入/HLE/GPU 初始化的完整验证引擎
（fork 自已成功的 FTDX 参考工程，已针对 CUSA02908 适配），③ 真实游戏 shader 渲出首帧与 SEGA logo 的验证记录。

> 参考工程 [`DivaFTAndroidAOT`](https://github.com/Ziran123lst/DivaFTAndroidAOT)
> （DIVA/FTDX CUSA08053 → Android/ARM64 原生 AOT）是**已成功的 DIVA 移植模板**，仅作参考。
> 其移植过程文档归档于 [`docs/reference/`](docs/reference/)（只读参考，勿与本项目文档混淆）。
> CUSA02908 与 CUSA08053 是两款不同游戏、不同引擎，不可直接复用地址。

> **新接手 / 新 AI 请先读 [`ds/README.md`](ds/README.md)**：那里有项目背景、构建与复现、
> 调试手册、当前卡点、逆向笔记、踩坑记录和工作协议，读完后无需回溯聊天记录即可继续。
>
> 若由 **Doubao** 接手，请直接读 [`doubao/README.md`](doubao/README.md) 与
> [`doubao/PROMPT.md`](doubao/PROMPT.md)：这是一份自包含移交包（含 Gemini 最新分析与 H2 探针证据）。

---

## 当前状态（2026-12-11）

| 项 | 状态 | 证据 |
|---|---|---|
| 游戏本体 + 补丁解包 | 完成 | 本体 v1.00 8.4 GB / 补丁 v1.02；FPKG 未加密 |
| AOT 静态重编译 | 完成 | `libbbaot.so` 29.3 MB，27,639 函数，lift 失败 0（不随仓库分发） |
| AOT 镜像 | 完成 | `boot-linked.bin` 14.2 MB，9 段 / 44,662 重定位，image_hash 已校验 |
| HLE 绑定 | 完成 | 640 绑定（606 契约 + 34 eboot gap），16 套测试 / 1035 断言全过 |
| 导入名解析 | 完成 | 646 导入中识别 565 个名称；契约 `data/contract_divax.tsv` |
| **GPU 首帧 fault** | **已修复** | `0x610e71` 根因 = `sceKernelCreateEventFlag` PS4 ABI 错误（句柄写 `*ef_out`）；补丁 `7b9351e`，实测 fault 0 次 |
| **实时游戏画面** | **已证实** | 引擎真实渲染出 **SEGA "Presented by" logo** 与 **"NOW LOADING"** 画面（1920×1080 截图），见 [`data/live_render/`](data/live_render/) ★ |
| **真实帧渲染闭环** | **已证实** | 帧捕获到完整真实帧：30 render pass / 27 draw、1920×1080、compute dispatch、深度缓冲；见 `HANDOFF/ask_capture_frame.txt` |
| **持续渲染推进** | **已证实** | `BB_FRAME_STATS` 逐帧 CSV 601 帧持续到 t=134s，draws/dispatches 逐帧累加；见 `data/live_render/frame_stats_601.csv` |
| 真实首帧渲染（离线） | 完成 | 真实游戏 shader 在真实 Vulkan 上渲出首帧（`tools/frame_render/`） |
| SEGA logo 开场画面 | 完成 | 真实游戏资源解出 logo 并由真实 shader 渲染 |
| Gnm/PM4 发射闭环 | 完成 | draw 命令由 `sceGnm*` 真实写出，`Driver writes: 32 of last 58` 实测 |
| 可运行验证引擎 | 完成 | `bb-probe` + `libbbgpu.so`：`CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh` 可完整构建 |

**诚实边界**：本机 x86-64 + lavapipe 软件 Vulkan 实测约 **2.5 FPS**，这是软件渲染性能，非真机表现。
已渲染出真实游戏画面（SEGA logo / NOW LOADING），渲染循环持续无死锁。
**当前卡点**：开场 logo 序列 SEGA → CRYPTON → **白屏停住**，未能进入标题界面 "Project DIVA X HD"；
已定位到主线程 `sceKernelWaitSema` 轮询（sema 5 高并发竞争），详见 [`HANDOFF/DIAG_SUMMARY.md`](HANDOFF/DIAG_SUMMARY.md)。
画面正确性与帧率仍需在 Adreno + Turnip 真机验证。不谎报为「完全可玩」。

---

## 目录结构

```
DivaXHDAndroidAOT/
├── port/runtime/          ★ DIVA X HLE 绑定层（640 绑定，可编译 + 测试）
│   ├── hle_*_divax.cpp      17 个模块（libc/kernel/posix/Fios/RTC/存档完整语义，
│   │                          Gnm/VideoOut 真实校验与提交桥，音视频/外设降级占位）
│   ├── divax_host_trap.cpp  AOT 宿主桩编组（寄存器/栈/XMM → HLE 调用）
│   ├── divax_loader.cpp     SELF/ELF 加载（导入/导出/重定位，实测真实 eboot）
│   ├── divax_pm4.cpp        PM4 命令流解析 + 后端装饰器
│   ├── divax_bootstrap.cpp  运行时装配（契约 → 640 HLE → 陷阱 → PM4 后端）
│   ├── include/divaft/      对应头文件
│   └── Makefile             make test 本机验证（含覆盖率闸门）
├── src/                   ★ 验证引擎 C runtime（probe + runtime_* + ngs2）
│   ├── import_names_cusa02908.inc   CUSA02908 NID→符号表（565 条）
│   ├── runtime_events.c             DIVA X 事件标志 / NeoMode / VideoOut 兜底 HLE
│   └── probe.c                      fault handler（GPR/调用链/field78 链诊断）
├── gpu/                   ★ shadPS4 图形核心 + Vulkan 后端 + shim（1699 文件）
│   ├── games/                       game profile（当前 generic 路径可用，XHD 专用 profile 待补）
│   ├── shadps4/ / shim/ / layer/    图形核心与驱动
│   └── third_party/                 fsr-vulkan / sirit / imgui(submodule) 等
├── cpu/ launcher/ packaging/ tests/   宿主 CPU 库、启动器、打包、引擎测试
├── tools/                 ★ 工具链（338 文件）
│   ├── analyze_pkg.py / farc_list.py / ps4_elf_imports.py / build_nid_dict.py
│   ├── gen_divax_contract.py / gen_hle_manifest.py / diff_contract.py
│   ├── shader_* / model_material_extract.py / sega_logo_extract.py
│   └── frame_render/            真实 shader 首帧 / PM4 / SEGA logo 渲染 harness
├── shader_build/          shader 翻译与签名验证（CMake）
├── scripts/               依赖拉取与脚本（fetch-deps / prepare / patches ...）
├── data/                  契约/索引（contract_divax.tsv、NID 字典、shader 清单、渲染结果 PNG）
├── docs/                  ★ 本项目文档（移植报告、进度、HLE 清单、首帧/SEGA logo 说明…）
│   └── reference/            归档的 FT 参考工程文档（只读参考）
├── build.sh / run.sh      引擎构建与试跑脚本
├── shell.nix / .gitmodules / LICENSE
└── README.md
```

---

## 快速开始

```bash
# 1) 构建可运行验证引擎（本机需 clang-18 + Vulkan headers + SDL3）
CC=clang-18 CXX=clang++-18 BB_LTO=OFF bash build.sh

# 2) HLE 单元测试（需同级 divaft-aot 参考工程；16 套 / 1035 断言）
make -C port/runtime test

# 3) CPU-only 导入/加载闭环验证
BB_GAME_DIR=<解密游戏目录> SDL_VIDEODRIVER=dummy \
  out/bb-probe <boot-linked.bin> --cpu-only \
  --content-profile <content.bin> --app0 <game> --user <user> --timeout 45

# 4) 完整 GPU 模式验证（Xvfb + lavapipe 软件渲染）
BB_GAME_DIR=<解密游戏目录> BB_DMEM_MB=12000 TU_DEBUG=sysmem BB_VBLANK_HZ=240 \
BB_IMPORT_STUBS=1 BB_NO_GPU_PATCH=1 VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
xvfb-run -a --server-args="-screen 0 1920x1080x24" \
env SDL_VIDEODRIVER=x11 out/bb-probe <boot-linked.bin> \
  --content-profile <content.bin> --app0 <game> --user <user> --timeout 70

# 看清 PKG / 分析导入
python3 tools/analyze_pkg.py "CUSA02908-本体1.00中文.pkg"
python3 tools/ps4_elf_imports.py eboot.bin --out imports.tsv
```

---

## 实时画面证据（可复现）

`data/live_render/` 里的截图是引擎在固定 Xvfb display 上真实跑出来的游戏画面，非离线渲染：

```bash
Xvfb :77 -screen 0 1920x1080x24 &
# 用 REPRODUCE/§4 的 GPU 命令，把 DISPLAY=:77 SDL_VIDEODRIVER=x11 传入，
# 加 BB_FRAME_STATS=1 BB_FRAME_LOG=/tmp/frames.csv；软件渲染下约 90s 后出现 SEGA logo。
DISPLAY=:77 import -window root /tmp/shot.png     # ImageMagick 抓屏
```

- `01_now_loading.png`：真实 "NOW LOADING" UI（青绿方块字）
- `02_sega_logo_gray.png` / `03_sega_logo_white.png`：真实 "Presented by SEGA" 开场（灰→白淡入）
- `frame_stats_601.csv`：601 帧逐帧数据，t=0→134s，draws/dispatches 逐帧累加，无死锁

---

## 技术路线

```
eboot.bin (x86-64)
   │ bb-recomp：FEXCore → FEX IR → LLVM IR → AArch64 .so
   ▼
libbbaot.so + boot-linked.bin        ← 静态重编译，零运行时 JIT
   │
运行时引擎：HLE 系统库（port/runtime + src）+ shadPS4 图形核心（gpu）
   ▼
Turnip Vulkan → Adreno（真机） / lavapipe（本机验证）
```

## 已验证的关键事实

1. **CUSA02908 = 《初音未来 -Project DIVA- X HD》**，SEGA（HP0177），2018 数字版，系统 3.00/3.70。
2. **PKG 是未加密 FPKG**，已用 ShadPs4Plus-PkgExtractor 完整解包（本体 8.4 GB / 10,133 文件）。
3. **着色器容器是 farc 不是 sbo**，规模 23,384 个（参考工程仅 262）。
4. **NID 全局稳定**：359 个同名函数中 349 个 NID 相同；参考工程 643 条契约仅 170 个真有实现，
   DIVA X 真正可复用 123 个。
5. **符号库名藏在动态标签**：格式 `<NID>#<lib_key>#<mod_key>`，需 `encode_id()` 还原。
6. **首帧 fault 根因**:`0x610e71` 的 `table[ctx].field78+0x18` 从未被写入（gdb 硬件观察点证明），
   属 GPU 首帧初始化路径缺口，非竞态、非 TLS 错误。详见 [移植报告 §4](docs/XHD_CUSA02908_PORT_REPORT.md)。

## 边界声明

- 不含任何游戏文件、密钥或解密工具。移植需用户自备**已解密**的正版 dump。
- 引擎派生自 FTDX 参考工程（GPL-2.0 / GPL-3.0），衍生作品需遵循同等许可；见 [LICENSE](LICENSE)。
- 游戏版权归 SEGA / Crypton Future Media 所有。
