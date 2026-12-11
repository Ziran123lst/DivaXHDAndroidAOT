# gdb 补丁实验：验证 fault 性质（临时把无效 rdi 换成合法 mmap 内存）
# 用法：把 REPRODUCE.md §4 GPU 命令中的 out/bb-probe 换成
#   gdb -batch -x HANDOFF/gdb_patch.cmd --args out/bb-probe（其余环境变量不变）
# 断点 0x800610e71 = guest 基址 0x800000000 + fault offset 0x610e71（guest 代码原生执行）。
# 预期：fault 从 0x610e71 前移到 0x6113d5（同一函数内第二处访问），证明同一根因。
set pagination off
set confirm off
handle SIGSEGV nostop noprint pass
break ev_create_event_flag
run
delete 1
break *0x800610e71
printf "=== breakpoint at fault insn, continuing ===\n"
continue
printf "=== STOPPED at fault. rdi=%p rip=%p ===\n", $rdi, $rip
set $buf = (unsigned long)mmap(0, 131072, 3, 0x22, -1, 0)
printf "=== mmap buf=%p ===\n", $buf
set $rdi = $buf
set $rbx = $buf
printf "=== patched rdi/rbx=%p, continue ===\n", $rdi
continue
printf "=== after patched continue ===\n"
bt
