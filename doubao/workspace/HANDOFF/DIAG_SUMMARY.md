# 白屏卡点诊断（title logo 未出现）

## 现象
- logo 序列：SEGA → CRYPTON → **白屏卡住**（brightness≈1，无文字），最多跑到 900s watchdog，未出现 "Project DIVA X HD" 标题。
- 渲染循环**持续推进**（CSV 到 t=885s，28 draws/frame），不是死锁，是游戏逻辑停在白屏。
- cross 键在白屏阶段无效（SEGA→CRYPTON 有效）。

## 根因线索（gdb + BB_TRACE_SEMA）
- 主线程（guest 主线程，跑 logo 流程）卡在 `sceKernelWaitSema` 4ms 轮询循环：
  `guest 0x5d531e call sceKernelWaitSema(sema=*(r14), need=1, timeout=4000us)`，
  返回 0x8002003c(ETIMEDOUT) 就重试。`BB_TRACE_SEMA` 显示 `wait semaphore 5 (need 1, count 0)` **12013 次**。
- Thread 63 "posix" 卡在 `ev_wait_event_flag(want=2, mode=0x21, timeout=NULL)` 无限等待（guest 0x59ad89）——signal 链可能断了。
- **sema 5 实际被 signal 198 次**（`count 15, waiters 7`），说明是高并发竞争（7 个 waiter 抢），
  不是"无人 signal"。主线程可能抢不到 sema 5，或等的其实是另一个 id。
- 另修了一个 bug：3 个 worker 卡在 `kernel_usleep(0xFFFFFDFC)`≈71min（负值当无符号），已修（cfc1a29），但非此卡点主因。

## 下一步（求助）
1. 需要确定主线程 logo 流程**真正等待的信号**（sema id 来源 `*r14`，或 event flag bit 2），
   以及为什么长时间抢不到/无人 set。
2. 建议：反汇编 guest `0x5d5300` 所在函数上游，找 `r14`（sema id 指针）的初始化；
   追踪 Thread 63 的 ef（want=2）谁该 set；对比参考工程（FTDX）同名流程。
3. 证据：HANDOFF/diag_sema_*.log.gz、diag_white_stacks.log.gz、diag_white_screen.png、
   ask_capture_frame.txt（渲染正常）；live_render/（SEGA/NOW LOADING 已出画面）。

## 状态
- 已达成：fault 全清、真实画面（SEGA logo + NOW LOADING）、持续渲染 601 帧、无死锁。
- 未达成：进入标题界面显示 "Project DIVA X HD" logo（卡在 CRYPTON 后白屏）。
