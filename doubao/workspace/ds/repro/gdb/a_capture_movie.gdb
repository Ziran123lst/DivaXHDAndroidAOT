# 阶段 A：跳过 logo，抓 seqOpening 的 movie 指针与状态
set pagination off
set confirm off
set $logo_done = 0
set $seq_hits = 0
set $movie = 0

b *0x8002a6850
commands
silent
if $logo_done == 0
  printf "LOGO first hit: state=0x%x -> force 0xe\n", *(unsigned int*)($rdi+0xfc)
  set *(unsigned int*)($rdi+0xfc) = 0xe
  set $logo_done = 1
end
continue
end

b *0x8001d0750
commands
silent
set $seq_hits = $seq_hits + 1
set $sub = *(unsigned long long*)($rdi+0xb0)
set $st = 0
if $sub != 0
  set $st = *(unsigned int*)($sub+0x10)
end
set $mv = *(unsigned long long*)($rdi+0xc8)
printf "SEQ#%d state=0x%x movie=%p", $seq_hits, $st, $mv
if $mv != 0
  printf " mstate=%d", *(int*)($mv+0xc)
end
printf "\n"
if $mv != 0 && $movie == 0
  set $movie = $mv
  printf "  >>> movie captured %p\n", $movie
end
if $seq_hits >= 30
  printf "PHASE_A_DONE movie=%p\n", $movie
  detach
  quit
end
continue
end
continue
