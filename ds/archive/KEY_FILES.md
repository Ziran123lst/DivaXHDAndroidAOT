# 关键文件索引

## 诊断能力（已编译进 out/bb-probe）

| 文件 | 位置 | 作用 |
|---|---|---|
| `src/probe.c` | ~L446–530 | fault handler：打印 16 个 guest GPR、rbp 调用链、`XHDCHAIN` 字段链解析 |
| `src/import_names_cusa02908.inc` | 566 行 | CUSA02908 NID→符号表（565 条），接入 runtime.c |
| `src/runtime_events.c` | 227 行 | DIVA X 事件标志/NeoMode/VideoOut 兜底 HLE |
| `src/runtime.c` | — | HLE resolve 链（GPU 优先，events 兜底）、`posix_` 前缀剥离 |
| `gpu/games/divax_hd.cpp` | 22 行 | CUSA02908 profile（走 generic，待补动态写入范围） |
| `gpu/games/game_profile.cpp` | — | profile 注册表（Bloodborne + DIVA X HD） |

## 参考工程来源（fork 的引擎）

引擎整体 fork 自已成功的 FTDX 工程（`DivaFTAndroidAOT` / CUSA08053），其移植过程文档归档在
`docs/reference/`（只读参考）。关键参考文档：
- `docs/reference/AHB_FIX_DIAGNOSIS.md` — AHB 修复诊断
- `docs/reference/PROJECT_HANDOFF.md` — 引擎项目交接
- `docs/reference/CRASH_NEWGAME_CUTSCENE.md` — 类似的「渲染上下文未初始化」崩溃案例（**强烈建议读**，与当前 fault 同类）
- `docs/reference/RECOMP_HOOKS.md` — guest 代码 hook 机制
- FT Guide §4「渲染上下文未初始化」（在归档文档里）：当前 fault 与它同类，其修复思路值得对照

## 本项目文档

| 文件 | 作用 |
|---|---|
| `docs/XHD_CUSA02908_PORT_REPORT.md` | 主报告，§4 是指令级根因全文 |
| `docs/移植报告.md` / `docs/移植进度.md` | HLE 移植结论与实测统计 |
| `docs/首帧渲染.md` / `docs/SEGA标志画面.md` | 离线 harness 渲出真实首帧/logo 的方法（画面对照） |
| `docs/GNM驱动PM4发射.md` / `docs/PM4翻译设计.md` | PM4 发射闭环设计 |

## 定位偏移的小抄

- guest 基址 `0x800000000`；guest offset = rip − base。
- eboot.elf 文件偏移 = guest vaddr + `0x4000`（vaddr 0 = 文件 0x4000）。
- 反汇编命令：`objdump -D -b binary -m i386:x86-64 --start-address=0x614e30 --stop-address=0x614ec0 <eboot.elf>`
- 本文用到的偏移：
  - fault 函数 `0x610e30`，fault 指令 `0x610e71`（文件 `0x614e71`）
  - 第二处 fault `0x6113d5`（文件 `0x6153d5`）
  - 调用者 `0x4fceb0`（文件同），`call` 在 `0x4fcf21`
  - 全局 table 指针：guest vaddr `0x98ca58`（objdump 显示 `0x990a58` 是文件偏移）
  - 全局断言/内存表：`0x8704a0`（运行时填充）

## 镜像与游戏数据（本机路径，交接时可能不同）

- `boot-linked.bin`：`/workspace/aot-out/.bbwork/data/boot-linked.bin`（14.2MB）
- `content.bin`：同目录（28B）
- 游戏目录：`/workspace/xhd-run`（需用户自备已解密正版 dump）
