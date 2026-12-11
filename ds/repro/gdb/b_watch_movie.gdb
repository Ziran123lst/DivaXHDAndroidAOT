# 阶段 B：对 movie+0xc 下硬件观察点，同时统计 videodec2 三个入口
set pagination off
set confirm off
set $n_dec = 0
set $n_flu = 0
set $n_gpi = 0
set $n_w = 0

b vd2_decode
commands
silent
set $n_dec = $n_dec + 1
printf "DECODE#%d\n", $n_dec
continue
end

b vd2_flush
commands
silent
set $n_flu = $n_flu + 1
printf "FLUSH#%d\n", $n_flu
continue
end

b vd2_get_picture_info
commands
silent
set $n_gpi = $n_gpi + 1
printf "GETPICINFO#%d\n", $n_gpi
continue
end

watch *(int*)($movie+0xc)
commands
silent
set $n_w = $n_w + 1
printf "WATCH#%d movie+0xc=%d pc=%p\n", $n_w, *(int*)($movie+0xc), $pc
printf "  movie dump:"
printf " +0x00=%d", *(int*)($movie+0x0)
printf " +0x04=%d", *(int*)($movie+0x4)
printf " +0x08=%d", *(int*)($movie+0x8)
printf " +0x0c=%d", *(int*)($movie+0xc)
printf " +0x10=%d", *(int*)($movie+0x10)
printf "\n"
bt 6
if $n_w >= 6
  printf "PHASE_B_DONE dec=%d flu=%d gpi=%d w=%d\n", $n_dec, $n_flu, $n_gpi, $n_w
  detach
  quit
end
continue
end
continue
