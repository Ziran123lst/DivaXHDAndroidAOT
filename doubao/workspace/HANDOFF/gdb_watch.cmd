# gdb 硬件写观察点：证明 field78+0x18 从未被写入
# 用法：把 REPRODUCE.md §4 GPU 命令中的 out/bb-probe 换成
#   gdb -batch -x HANDOFF/gdb_watch.cmd --args out/bb-probe（其余环境变量不变）
# 观察点地址 0x101b73b6f8 = fault_repro.log 里 field78(0x101b73b6e0)+0x18。
# 该地址由 DMEM 分配，同构建/环境下稳定；若变化，用日志的 XHDCHAIN 行更新它。
set pagination off
set confirm off
handle SIGSEGV nostop noprint pass
break ev_create_event_flag
run
printf "=== at ev_create_event_flag, DMEM ready ===\n"
watch *(unsigned long*)0x101b73b6f8
printf "=== watchpoint set on field78+0x18 ===\n"
continue
printf "=== stopped after continue ===\n"
bt
