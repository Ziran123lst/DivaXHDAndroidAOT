# 问题交接包：DIVA X HD (CUSA02908) GPU 首帧 fault

> 本目录是一个**自包含的问题交接包**，供另一个 AI / 工程师接手排查 `0x610e71` guest fault。
> 目标：让接手者无需回溯对话，读完本目录即可继续工作。

---

## 🤖 给接手 AI 的提示词（请直接复制使用）

```
你接手一个 PS4 游戏移植项目的调试任务。项目是《初音未来 Project DIVA X HD》(CUSA02908)
的 AOT/HLE 原生移植，仓库 DivaXHDAndroidAOT（本地 /workspace/pdxhd-aot）。

【背景】
- 参照已成功的 FTDX (CUSA08053) 移植工程 fork 了一台 x86-64 验证引擎（bb-probe + libbbgpu.so），
  用于在 PC 上加载 DIVA X 的 boot-linked.bin，验证导入/HLE/GPU 初始化。
- 引擎已能完成：镜像加载(12.68MB/9段/44662重定位)、导入 100% 解析、GPU 初始化、
  进入游戏资源加载(28 线程)、splash 隐藏。CPU-only 模式 0 fault（跑到 watchdog）。
- 但在完整 GPU 模式下稳定复现一个 guest fault，卡在首帧渲染之前。

【当前问题（精确）】
- fault: `Guest fault (signal 11) at guest offset 0x610e71, address 0xe84e`
- 已定位到指令级根因：fault 函数 0x614e30 访问 `movzbl 0xe566(%rdi)`，
  现场 rdi=0x2e8（无效裸 offset），0x2e8+0xe566=0xe84e。
- 直接调用者 0x4fceb0 算 `rbx = 0x2e8 + [table[ctx].field78 + 0x18]` 传入 rdi。
- 运行时实测：table[ctx=0].field78=0x101b73b6e0 是有效对象，但 +0x18=0（唯一缺失字段）。
- gdb 硬件观察点证明：该字段在 GPU 初始化→资源加载→splash 全程**从未被写入**（初始化路径缺失，非竞态）。
- 补丁实验：把 rdi 换成合法 mmap 内存后 fault 前移到 0x6113d5（同一函数 `test %rdx,0x3e0(%rcx,%rax,1)`）。
  说明 +0x18 应指向一个约 0xe566 字节、内含 0x450 步长结构数组的 DIVA 内部对象。

【你的任务】
找到谁应该分配/填充 table[ctx].field78+0x18（这个约 58KB 的内部对象），以及为什么在 GPU 路径下
这一步没执行/被跳过，然后修复它，让引擎推进过首帧渲染。重点怀疑某个 HLE 函数返回值被 stub 吞掉
（返回 0）导致分配分支被跳过。

【必读文件（按顺序）】
1. HANDOFF/README.md（本文件，含提示词）
2. HANDOFF/PROBLEM.md（问题完整描述 + 已确认/已排除的事实）
3. HANDOFF/REPRODUCE.md（构建 + 复现命令，逐字可用）
4. HANDOFF/KEY_FILES.md（关键代码位置索引）
5. docs/XHD_CUSA02908_PORT_REPORT.md §4（指令级根因全文）
6. HANDOFF/fault_repro.log（干净的真实 fault 日志证据）

【约束】
- 不要修改 FT 参考工程仓库（DivaFTAndroidAOT），只在 XHD 仓库工作。
- 本机是 x86-64 + lavapipe 软件 Vulkan；真机画面/帧率无法在此验证。
- 完整游戏画面尚未跑通，不要谎报「已可玩」。

【开始】
先读 PROBLEM.md 和 REPRODUCE.md，确认你能复现 fault，再从「谁该写 field78+0x18」继续。
```

---

## 目录内容

| 文件 | 用途 |
|---|---|
| `PROBLEM.md` | 问题精确描述：现场、根因、已确认事实、已排除假设、下一步方向 |
| `REPRODUCE.md` | 环境依赖、构建命令、CPU-only/GPU 复现命令（逐字可用） |
| `KEY_FILES.md` | 关键源码/头文件位置索引（引擎、HLE、诊断、game profile） |
| `fault_repro.log` | 真实 GPU 模式 fault 的完整日志（含 GPR/调用链/XHDCHAIN 证据） |
| `gdb_watch.cmd` | gdb 硬件观察点脚本（证明字段从未被写） |
| `gdb_patch.cmd` | gdb 补丁实验脚本（替换 rdi 验证 fault 性质） |

## 一句话概括

GPU 首帧路径上，`table[ctx].field78+0x18` 应指向的约 58KB 内部对象从未被初始化 →
`rbx` 停在裸 offset `0x2e8` → fault 函数 `0x614e30` 解引用 `0xe84e` 崩溃。找初始化责任方。
