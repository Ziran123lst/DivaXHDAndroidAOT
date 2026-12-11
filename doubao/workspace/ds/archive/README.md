# archive · 历史交接原文

这些是接手过程中产生的原始求助/诊断文档，**保留原样**，用于追溯证据与上下文。
其中的「当前状态」可能已经过时，以 [../05-当前状态与卡点.md](../05-当前状态与卡点.md) 为准。

| 文件 | 时间 | 内容 | 是否过时 |
|---|---|---|---|
| `ASK.md` | 2026-12-11 | 渲染闭环后的问题 A/B（compute 哨兵值、推进稳定性） | 问题 A 已确认非缺陷；B 已修正 |
| `ASK3.md` | 2026-12-11 | 状态 0x9 三帧/六帧采样：AET 非空、未暂停、每帧 +1，白屏是 `logo_all` 白底 | 结论仍有效 |
| `ASK4.md` | 2026-12-11 | 越过 logo 后：seqOpening 影片恒 playing、`Decode` 0 次；68.8 MB/帧上传量化 | 结论仍有效；性能归因已在 ds/05 修正 |
| `DIAG_SUMMARY.md` | 2026-12-11 | 白屏期主线程 sema 5 轮询、Thread 63 event flag 等待 | 阶段已越过，线索仍可参考 |
| `KEY_FILES.md` | 2026-12-10 | 旧的关键文件/地址索引 | 部分地址与路径已变，仅作参考 |
| `HANDOFF-README.md` | 2026-12-10 | 最早的交接包说明（0x610e71 fault 时期） | **已过时**，fault 已修复 |

## 阅读建议

1. 先读 `ASK3.md` + `ASK4.md`，它们对应「当前卡点」的直接前史；
2. `DIAG_SUMMARY.md` 只在需要查白屏期同步问题时看；
3. `HANDOFF-README.md` 是历史档案，**不要按里面的任务继续排查 fault**（已修复）。

> 归档文件是**原样复制**，其中的相对链接（如 `ASK.md`、`REPRODUCE.md`、`fault_repro.log`）
> 指向原来的 `HANDOFF/` 目录，在本目录下可能失效；需要原文时去 `HANDOFF/` 找。

## 相关证据文件（仍在 HANDOFF/）

| 文件 | 内容 |
|---|---|
| `HANDOFF/diag_state9_framestats.log` | 白屏期逐帧统计 |
| `HANDOFF/ask_capture_frame.txt` | 完整帧捕获（30 pass / 27 draw） |
| `HANDOFF/ask_frames_continuous.csv` | 361 帧持续渲染 CSV |
| `HANDOFF/diag_sema_*.log.gz` | 信号量跟踪 |
| `HANDOFF/fault_repro.log` | 旧 fault 现场（历史） |
