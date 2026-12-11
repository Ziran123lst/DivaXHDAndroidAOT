# 追踪 videodec2 各入口的实际调用，并打印 CreateDecoder 的 guest 返回地址
set pagination off
set confirm off
b vd2_create_decoder
commands
silent
printf "\n=== CREATE_DECODER ===\n"
bt 6
continue
end
b vd2_decode
commands
silent
printf "=== DECODE ===\n"
bt 6
continue
end
b vd2_flush
commands
silent
printf "=== FLUSH ===\n"
continue
end
b vd2_get_picture_info
commands
silent
printf "=== PICINFO ===\n"
continue
end
b vd2_allocate_compute_queue
commands
silent
printf "=== ALLOC_QUEUE ===\n"
bt 4
continue
end
continue
