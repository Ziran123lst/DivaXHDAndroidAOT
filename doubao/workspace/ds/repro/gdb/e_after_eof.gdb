set pagination off
set confirm off
set $n = 0
b vd2_decode
commands
silent
set $n = $n + 1
if $n == 1 || $n % 20 == 0
  printf "DECODE#%d\n", $n
end
continue
end
b *0x8001d0750
commands
silent
set $mv = *(unsigned long long*)($rdi+0xc8)
set $st = 0
if *(unsigned long long*)($rdi+0xb0) != 0
  set $st = *(unsigned int*)(*(unsigned long long*)($rdi+0xb0)+0x10)
end
printf "SEQ state=0x%x movie=%p mstate=%d dec=%d\n", $st, $mv, $mv ? *(int*)($mv+0xc) : -1, $n
if $mv != 0 && *(int*)($mv+0xc) == 5
  printf "MOVIE_FINISHED but sequence still alive\n"
end
continue
end
continue
