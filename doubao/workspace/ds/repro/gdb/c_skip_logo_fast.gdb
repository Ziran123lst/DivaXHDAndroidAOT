# 仅用于加速调试：把 logo AET 快进到末帧，让真实状态机自然走完 8->9->a->b->c->e
# 不要用它的结果去证明任何逻辑，它只改时间轴
set pagination off
set confirm off
b *0x8002a6850
commands
silent
set $st = *(unsigned int*)($rdi+0xfc)
if $st == 8 || $st == 9 || $st == 10
  set $aet = *(unsigned long long*)($rdi+0xd8)
  if $aet != 0
    set *(float*)($aet+0x98) = 100000.0
  end
end
if $st == 12
  set *(float*)($rdi+0xf4) = -1.0
end
continue
end
continue
