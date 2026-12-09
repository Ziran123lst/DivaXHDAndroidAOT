// divax-port — libScePosix HLE 适配（DIVA X / CUSA02908）
// 用 DIVA X 的 NID 注册 PS4 POSIX 函数。语义参考 shadPS4 kernel/threads 与
// divaft-aot 的 hle_kernel.cpp；同步对象用宿主 backing、按 guest 句柄索引，
// 不假设 guest 结构体布局。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <pthread.h>

namespace divaft {

// 把 libScePosix 的 HLE 函数注册到 wire（使用 DIVA X 的 NID）。
// 返回成功注册的条数。
size_t RegisterPosixDivaxHle(HleWire& wire);

// 释放本模块持有的全部宿主同步对象与线程记录（进程/测试收尾时调用）。
// 不调用也能跑，但 lazy 创建的对象会留在表里，LeakSanitizer 会报泄漏。
void DivaxPosixSyncCleanup();

// libkernel 的 scePthread* 与 libScePosix 的 pthread_* 是同一批对象（只是 NID 不同），
// 因此共用本模块的 backing 表：键是 guest 侧 pthread_*_t 的地址。
namespace posix_backing {

// 取（必要时创建）同步对象；返回的指针由本模块持有，调用方不要释放。
pthread_mutex_t* Mutex(uint64_t guest_addr);
pthread_cond_t* Cond(uint64_t guest_addr);
// 销毁并从表中移除；不存在返回 false。
bool ReleaseMutex(uint64_t guest_addr);
bool ReleaseCond(uint64_t guest_addr);

// guest 线程入口：走 divax_guest_call.h 的调用器；未注入时线程体把 arg 当返回值
// （便于本机测试）。
uint64_t ThreadCreate(uint64_t thread_addr, uint64_t entry, uint64_t arg, const char* name);
uint64_t ThreadJoin(uint64_t thread_addr, uint64_t retval_addr);
uint64_t ThreadDetach(uint64_t thread_addr);

}  // namespace posix_backing

}  // namespace divaft
