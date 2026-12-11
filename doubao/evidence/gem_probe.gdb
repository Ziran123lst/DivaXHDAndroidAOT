set pagination off
set confirm off
set $tick=0
set $vid=0
set $aud=0
b *0x8001d05e0
commands
silent
set $tick=$tick+1
printf "TICK#%d movie=%p has_vid=%u has_aud=%u mstate=%u play=%u\n", $tick, $rdi, *(unsigned char*)($rdi+8), *(unsigned char*)($rdi+9), *(unsigned int*)($rdi+0xc), *(unsigned char*)($rdi+0x10)
if $tick>=6 && $vid>=3 && $aud>=3
  printf "PROBE_DONE tick=%d vid=%d aud=%d\n", $tick,$vid,$aud
  detach
  quit
end
continue
end
b *0x8004436d0
commands
silent
set $vid=$vid+1
set $wrap=*(unsigned long long*)($rdi+0x48)
set $avc=($wrap!=0) ? *(unsigned long long*)($wrap+8) : 0
printf "VID#%d obj=%p state40=%u target_bc=%u avc=%p", $vid, $rdi, *(unsigned int*)($rdi+0x40), *(unsigned int*)($rdi+0xbc), $avc
if $avc!=0
  printf " st3d0=%llu q330=%llu eof3da=%u deccnt3dc=%u\n", *(unsigned long long*)($avc+0x3d0), *(unsigned long long*)($avc+0x330), *(unsigned char*)($avc+0x3da), *(unsigned int*)($avc+0x3dc)
else
  printf "\n"
end
if $tick>=6 && $vid>=3 && $aud>=3
  printf "PROBE_DONE tick=%d vid=%d aud=%d\n", $tick,$vid,$aud
  detach
  quit
end
continue
end
b *0x800505e40
commands
silent
set $aud=$aud+1
printf "AUD#%d ch0=%p st70=%u st74=%u\n", $aud, $rdi, *(unsigned int*)($rdi+0x70), *(unsigned int*)($rdi+0x74)
if $tick>=6 && $vid>=3 && $aud>=3
  printf "PROBE_DONE tick=%d vid=%d aud=%d\n", $tick,$vid,$aud
  detach
  quit
end
continue
end
continue
