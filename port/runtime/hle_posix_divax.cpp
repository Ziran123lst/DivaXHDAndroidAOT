// divax-port — libScePosix HLE 适配（DIVA X / CUSA02908）
//
// 背景：PS4 的 NID 全局稳定（同名函数 NID 相同），但 divaft-aot 参考工程
// 把 10 个 posix_pthread_* 换成了自造 NID，导致 DIVA X 的同名函数无法按 NID 复用。
// 本文件用 DIVA X 的真实 NID 重新注册这些函数，逻辑与参考工程/shadPS4 对齐。
//
// 设计（与 divaft-aot hle_kernel.cpp 一致）：
//   - 同步对象（mutex/cond）用宿主 pthread 对象，按 guest 句柄（整数）索引，
//     不假设 guest 内部结构布局。
//   - guest 指针恒等映射（a[i] 即真实宿主地址）。
//   - 错误码：EINVAL=22（PS4 POSIX 与 Linux 一致）。
//   - 线程对象记录 retval/done/detached，join/detach 正确清理。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_posix_divax.h"

#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <fcntl.h>
#include <sys/stat.h>

namespace divaft {
namespace {

constexpr uint64_t EINVAL_ = 22;

// 与 divaft-aot hle_kernel.cpp 相同的共享状态模型。
std::mutex g_sync_mu;
std::unordered_map<uint64_t, pthread_mutex_t*> g_mutexes;
std::unordered_map<uint64_t, pthread_cond_t*> g_conds;

struct GuestThread {
  std::thread th;
  uint64_t retval = 0;
  bool done = false;
  bool detached = false;
};
std::unordered_map<uint64_t, GuestThread*> g_threads;

pthread_mutex_t* GetMutex(uint64_t h) {
  auto it = g_mutexes.find(h);
  return it == g_mutexes.end() ? nullptr : it->second;
}
pthread_cond_t* GetCond(uint64_t h) {
  auto it = g_conds.find(h);
  return it == g_conds.end() ? nullptr : it->second;
}

// timespec guest 布局（秒, 纳秒 两个 int64）
struct Timespec { int64_t sec; int64_t nsec; };

}  // namespace

size_t RegisterPosixDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto reg = [&](const char* nid, HleFn fn) {
    wire.Register(nid, "libScePosix", nid, std::move(fn));
    ++n;
  };
  // 说明：name 字段用 nid 占位（Register 仅按 nid 索引绑定；
  // 真实函数名由 HleWire::ContractName 从契约查得）。

  // ---------- 文件描述符 ----------
  reg("bY-PO6JhzhQ", [](const uint64_t* a, unsigned) -> uint64_t {  // posix_close
    return ::close(static_cast<int>(a[0])) == 0 ? 0 : 1; });
  reg("wuCroIGjt2g", [](const uint64_t* a, unsigned) -> uint64_t {  // posix_open
    // (path, flags, mode) —— guest 字符串恒等映射
    int fd = ::open(reinterpret_cast<const char*>(a[0]), static_cast<int>(a[1]),
                    static_cast<mode_t>(a[2]));
    return fd >= 0 ? static_cast<uint64_t>(fd) : static_cast<uint64_t>(-1); });
  reg("AqBioC2vF3I", [](const uint64_t* a, unsigned) -> uint64_t {  // posix_read
    ssize_t r = ::read(static_cast<int>(a[0]), reinterpret_cast<void*>(a[1]), static_cast<size_t>(a[2]));
    return r >= 0 ? static_cast<uint64_t>(r) : static_cast<uint64_t>(-1); });
  reg("NN01qLRhiqU", [](const uint64_t* a, unsigned) -> uint64_t {  // posix_rename
    return ::rename(reinterpret_cast<const char*>(a[0]), reinterpret_cast<const char*>(a[1])) == 0 ? 0 : 1; });

  // ---------- 内存 ----------
  reg("UqDGjXA5yUM", [](const uint64_t* a, unsigned) -> uint64_t {  // posix_munmap
    // PS4 的 munmap(addr, len) —— guest 内存由 GuestMemoryManager 管理，
    // 这里不真正释放宿主映射（避免破坏 guest 堆），仅记录型返回成功。
    (void)a; return 0; });

  // ---------- 互斥锁 ----------
  // 参考工程的 scePthreadMutexInit 状态在本文件不可见，因此这里对未在表中
  // 的句柄采用 lazy 创建（递归型，避免启动期重锁死锁），保证独立可用。
  auto ensure_mutex = [](uint64_t h) -> pthread_mutex_t* {
    std::lock_guard<std::mutex> lk(g_sync_mu);
    if (auto* m = GetMutex(h)) return m;
    auto* m = new pthread_mutex_t;
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &attr);
    pthread_mutexattr_destroy(&attr);
    g_mutexes[h] = m;
    return m;
  };
  reg("7H0iTOciTLo", [ensure_mutex](const uint64_t* a, unsigned) -> uint64_t {  // mutex_lock
    if (!a[0]) return EINVAL_;
    pthread_mutex_t* m = ensure_mutex(a[0]);
    return pthread_mutex_lock(m) == 0 ? 0 : EINVAL_; });
  reg("2Z+PpY6CaJg", [](const uint64_t* a, unsigned) -> uint64_t {  // mutex_unlock
    pthread_mutex_t* m;
    { std::lock_guard<std::mutex> lk(g_sync_mu); m = GetMutex(a[0]); }
    if (!m) return EINVAL_;
    return pthread_mutex_unlock(m) == 0 ? 0 : EINVAL_; });
  reg("ltCfaGr2JGE", [](const uint64_t* a, unsigned) -> uint64_t {  // mutex_destroy
    std::lock_guard<std::mutex> lk(g_sync_mu);
    auto it = g_mutexes.find(a[0]);
    if (it == g_mutexes.end()) return 0;
    pthread_mutex_destroy(it->second); delete it->second; g_mutexes.erase(it);
    return 0; });

  // ---------- 条件变量 ----------
  auto ensure_cond = [](uint64_t h) -> pthread_cond_t* {
    std::lock_guard<std::mutex> lk(g_sync_mu);
    if (auto* c = GetCond(h)) return c;
    auto* c = new pthread_cond_t;
    pthread_cond_init(c, nullptr);
    g_conds[h] = c;
    return c;
  };
  reg("mkx2fVhNMsg", [ensure_cond](const uint64_t* a, unsigned) -> uint64_t {  // cond_broadcast
    if (!a[0]) return EINVAL_;
    return pthread_cond_broadcast(ensure_cond(a[0])) == 0 ? 0 : EINVAL_; });
  reg("RXXqi4CtF8w", [](const uint64_t* a, unsigned) -> uint64_t {  // cond_destroy
    std::lock_guard<std::mutex> lk(g_sync_mu);
    auto it = g_conds.find(a[0]);
    if (it == g_conds.end()) return 0;
    pthread_cond_destroy(it->second); delete it->second; g_conds.erase(it);
    return 0; });
  reg("2MOy+rUfuhQ", [ensure_cond](const uint64_t* a, unsigned) -> uint64_t {  // cond_signal
    if (!a[0]) return EINVAL_;
    return pthread_cond_signal(ensure_cond(a[0])) == 0 ? 0 : EINVAL_; });
  reg("27bAgiJmOh0", [ensure_cond, ensure_mutex](const uint64_t* a, unsigned) -> uint64_t {  // cond_timedwait
    // (cond, mutex, timespec*) —— 用绝对时间（pthread_cond_timedwait 要求）
    if (!a[0] || !a[1]) return EINVAL_;
    pthread_cond_t* c = ensure_cond(a[0]);
    pthread_mutex_t* m = ensure_mutex(a[1]);
    auto* ts = reinterpret_cast<const Timespec*>(a[2]);
    int64_t ns = ts ? (ts->sec * 1000000000LL + ts->nsec) : 0;
    if (ns < 0) ns = 0;
    timespec abs{};
    clock_gettime(CLOCK_REALTIME, &abs);
    abs.tv_sec += ns / 1000000000LL;
    abs.tv_nsec += ns % 1000000000LL;
    if (abs.tv_nsec >= 1000000000LL) { abs.tv_sec++; abs.tv_nsec -= 1000000000LL; }
    return pthread_cond_timedwait(c, m, &abs) == 0 ? 0 : EINVAL_; });
  reg("Op8TBGY5KHg", [ensure_cond, ensure_mutex](const uint64_t* a, unsigned) -> uint64_t {  // cond_wait
    if (!a[0] || !a[1]) return EINVAL_;
    return pthread_cond_wait(ensure_cond(a[0]), ensure_mutex(a[1])) == 0 ? 0 : EINVAL_; });

  // ---------- 时间 ----------
  reg("yS8U2TGCe1A", [](const uint64_t* a, unsigned) -> uint64_t {  // nanosleep
    auto* req = reinterpret_cast<const Timespec*>(a[0]);
    if (!req) return EINVAL_;
    timespec r{req->sec, req->nsec};
    return ::nanosleep(&r, nullptr) == 0 ? 0 : EINVAL_; });

  // ---------- 线程属性（形式参数，安全默认） ----------
  reg("zHchY8ft5pk", [](const uint64_t*, unsigned) -> uint64_t {  // attr_destroy
    return 0; });
  reg("JKyG3SWyA10", [](const uint64_t*, unsigned) -> uint64_t {  // attr_setguardsize
    return 0; });
  reg("euKRgm0Vn2M", [](const uint64_t*, unsigned) -> uint64_t {  // attr_setschedparam
    return 0; });
  reg("2Q0z6rnBrTE", [](const uint64_t*, unsigned) -> uint64_t {  // attr_setstacksize
    return 0; });

  // ---------- 线程 ----------
  reg("+U1R4WtXvoc", [](const uint64_t* a, unsigned) -> uint64_t {  // detach
    std::lock_guard<std::mutex> lk(g_sync_mu);
    auto it = g_threads.find(a[0]);
    if (it == g_threads.end()) return 0;
    GuestThread* gt = it->second; g_threads.erase(it);
    if (gt->done) delete gt;
    else { gt->detached = true; gt->th.detach(); }
    return 0; });
  reg("7Xl257M4VNI", [](const uint64_t* a, unsigned) -> uint64_t {  // equal
    return a[0] == a[1] ? 1 : 0; });
  reg("h9CcP3J0oVM", [](const uint64_t* a, unsigned) -> uint64_t {  // join
    GuestThread* gt = nullptr;
    { std::lock_guard<std::mutex> lk(g_sync_mu);
      auto it = g_threads.find(a[0]);
      if (it == g_threads.end()) return 0;
      gt = it->second; g_threads.erase(it); }
    gt->th.join();
    if (a[1]) *reinterpret_cast<uint64_t*>(a[1]) = gt->retval;
    delete gt;
    return 0; });
  reg("EotR8a3ASf4", [](const uint64_t*, unsigned) -> uint64_t {  // self
    return static_cast<uint64_t>(pthread_self()); });
  reg("B5GmVDKwpn0", [](const uint64_t*, unsigned) -> uint64_t {  // yield
    sched_yield(); return 0; });

  return n;
}

}  // namespace divaft
