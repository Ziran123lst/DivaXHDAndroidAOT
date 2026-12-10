# 问题精确描述：0x610e71 guest fault

## 现象

| 项 | 值 |
|---|---|
| fault | `Guest fault (signal 11) at guest offset 0x610e71, address 0xe84e` |
| 触发条件 | **仅完整 GPU 模式**；CPU-only 模式 0 fault（跑到 watchdog 超时） |
| 位置 | splash 隐藏后、首帧渲染前；`Driver writes: 0 of the last 0`（GnmDriver 尚未写任何命令缓冲） |
| 稳定性 | 100% 稳定复现 |
| guest 基址 | `0x800000000`（rip `0x800610e71` − base = `0x610e71`） |
| ELF 映射 | eboot.elf 为 FreeBSD OS-specific ELF，无 section header；vaddr 0 = 文件偏移 0x4000；guest `0x610e71` = 文件 `0x614e71` |

## fault 指令（反汇编 `objdump -D -b binary -m i386:x86-64`）

```asm
; fault 函数入口 guest 0x610e30（文件 0x614e30）
614e30: push rbp ; mov rsp,rbp ; push r15/r14/r13/r12/rbx ; sub $0xd8,rsp
614e71: movzbl 0xe566(%rdi),%ecx   ← FAULT：对对象 +0xe566 的 flag 字节读-或-写
614e85: or  %edx,%ecx
614e8c: mov  %cl,0xe566(%rdi)
```

fault 现场 GPR（来自引擎内建 dump + GDB 交叉验证）：

```
rax=0x14 rcx=0x2 rdx=0x4 rbx=0 rsp=0x801723be0 rbp=0x801723ce0 rsi=0x2 rdi=0x2e8
r8=0 r9=0x13 r10=0x801723d18 r11=0 r12=0x80098ca58 r13=0 r14=<TCB+TLS> r15=0x101ac78d60
```

`rdi=0x2e8`，`0x2e8 + 0xe566 = 0xe84e`（= fault address）→ **传入的对象指针是无效低地址 0x2e8**。

## guest 调用链（引擎 fault handler 遍历 rbp 链）

```
0x610e71 (fault) ← 0x4f8f26 ← 0x78cff ← 0x525d1d ← 0x76d2d
                ← 0x76b78 ← 0x525655 ← 0x44210e ← 0x5463ff (≈entry 0x5463c0，主线程初始化)
```

## 直接调用者（确定性根因）

调用者 `0x4fceb0`（文件 `0x4fceb0`），关键序言：

```asm
4fcec1: mov 0x8704a0(%rip),%rax    ; 全局断言/内存表指针（文件初值 0，运行时填充）
4fced2: mov $0x2e8,%ebx            ; rbx = 0x2e8  ← 固定 offset 基址
4fcee8: mov %fs:0(→gs:0),%rax      ; guest TCB（加载器已把 fs:[0] 重写为 gs:[0]）
4fcef1: add 0x870518(%rip),%rax    ; +TLS 偏移 → r14 = 目标 TLS 变量地址
4fcf00: mov (%r12),%rax            ; r12→全局 table 指针（guest vaddr 0x98ca58）
4fcf09: movslq (%r14),%r13         ; r13 = TLS 索引 = 0（第 0 个 context）
4fcf10: mov 0x78(%rax,%rcx),%rax   ; rax = table[ctx].field78
4fcf1a: add 0x18(%rax),%rbx        ; rbx = 0x2e8 + [rax+0x18]  → 传入的 rdi
4fcf21: call 0x610e30
```

**根因**：`add 0x18(%rax),%rbx` 加数为 0 → `table[ctx=0].field78 → +0x18` 未初始化 →
`rbx` 停在裸 offset `0x2e8` 被当作对象指针传入。

## 已确认事实（运行时实测，非推断）

fault 现场用 `process_vm_readv` 解析引用链（见 `fault_repro.log` 的 `XHDCHAIN` 行）：

```
XHDCHAIN tls_idx=0 r12=0x80098ca58 table=0x101c181f50 field78=0x101b73b6e0 [field78+0x18]=0
  field78+0x00 = 0x101bfc7990   (+0x08 = 0x101bfc7800)   (+0x10 = 0x101b70fc88)  ← 合法指针
  field78+0x18 = 0              ← 唯一缺失项
  field78+0x20 = 0x100000003
  field78+0x30 = 0x746c7561666544  ("Default", 内联短串)
  field78+0x40 = 0xff0000       (RGB 主题色)
```

`field78` 是**有效对象**（前 3 字段合法、含主题名与颜色），**唯独 `+0x18` 为 0**。

## 已排除的假设（不要重复走）

1. ~~整个渲染上下文未建立~~ — field78 对象有效，只缺一个字段。
2. ~~线程竞态写坏~~ — gdb 硬件观察点（`gdb_watch.cmd`）证明该字段全程从未被写。
3. ~~TLS/段寄存器错误~~ — FS→GS 重写已验证正常（镜像内 FS count=0 / GS count=853）。
4. ~~导入未解析~~ — 致命未绑定 NID = 0，剩余 24 个 STUB 均为可选/呈现相关，不阻塞。
5. ~~sparse arena 内存不足~~ — 8192/4096 MiB 探针失败但有 1024 MiB fallback，非致命。

## gdb 实验结论

- **观察点**（`gdb_watch.cmd`）：在早期 HLE `ev_create_event_flag` 处对 `field78+0x18` 下硬件写观察点，
  一路跑到 fault **零触发** → 字段从未被写，属初始化路径缺失。
- **补丁实验**（`gdb_patch.cmd`）：停在 0x610e71，把 rdi/rbx 从 0x2e8 换成合法 mmap 内存后继续，
  fault 前移到 `0x6113d5`（同一函数 `0x614e30` 内 `test %rdx,0x3e0(%rcx,%rax,1)`，`imul $0x450`）。

第二个 fault 反汇编：

```asm
6153cd: imul $0x450,-0x80(%rbp),%rax
6153d5: test %rdx,0x3e0(%rcx,%rax,1)   ← 第二处 fault；rcx=-0x78(%rbp)=同一 rdi
6153e6: movzbl 0xe565(%rsi),%ecx
```

两个 fault 同一根：`+0x18` 应提供一个约 **0xe566 字节（~58KB）**、内含 `0x450` 字节步长结构数组的
DIVA 内部对象（疑似每帧/每场景资源状态位图）。任意零内存只能让 fault 前移，无法真正修复。

## 下一步方向（按优先级）

1. **找初始化责任方**：该字段从不被写。方法：
   - 在 `field78` 对象首次出现时对其 `+0x18` 下观察点（需早于 `ev_create_event_flag`），
     或静态分析调用者 `0x4fceb0` 之前谁应填该指针。
   - 重点排查 GPU 路径上返回值被 HLE stub 吞掉的调用点（某函数返回 0 导致分配分支被跳过）。
   - 相关全局：`table` 指针经 `r12=&0x98ca58`（guest vaddr；文件偏移 0x990a58）、`0x8704a0`（运行时填充）。
2. **补 CUSA02908 Game Profile**：`gpu/games/divax_hd.cpp` 已建（走 generic）；按需补动态写入范围。
3. **真机验证**：本机软件渲染只验证逻辑闭环；图形/帧率需 Adreno + Turnip。
