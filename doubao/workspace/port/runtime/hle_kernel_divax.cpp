// divax-port — libkernel HLE（DIVA X / CUSA02908，60 个导入）
//
// libkernel 是 PS4 的系统调用面：信号量/事件标志/事件队列、直接内存、文件、
// 时间、模块加载、线程与同步原语。DIVA X 的 eboot 直接导入这些函数，
// 没有随附 PRX 可兜底，必须由 HLE 提供。
//
// 设计要点：
//   - 同步对象（sema/eventflag/equeue）用宿主对象做 backing，guest 只拿到整型句柄，
//     不假设 guest 侧结构布局。
//   - 线程与 pthread_* 走 posix_backing（与 libScePosix 共用同一套对象，
//     因为 scePthreadMutexInit 与 pthread_mutex_lock 操作的是同一个 guest 地址）。
//   - 文件操作复用 libSceFios2 的挂载表（DivaxFiosMapPath），"/app0" 等路径一致。
//   - 错误码：SCE_KERNEL_ERROR_* = 0x80020000 | errno（与 shadPS4 orbis_error.h 一致）。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_kernel_divax.h"

#include "divaft/hle_common.h"
#include "divaft/hle_fios_divax.h"
#include "divaft/hle_posix_divax.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace divaft {
namespace {

constexpr int32_t kOk = 0;
constexpr int32_t kEINVAL = static_cast<int32_t>(0x80020016);
constexpr int32_t kESRCH = static_cast<int32_t>(0x80020003);
constexpr int32_t kEBUSY = static_cast<int32_t>(0x80020010);
constexpr int32_t kEAGAIN = static_cast<int32_t>(0x80020023);
constexpr int32_t kETIMEDOUT = static_cast<int32_t>(0x8002003C);
constexpr int32_t kENOENT = static_cast<int32_t>(0x80020002);
constexpr int32_t kEBADF = static_cast<int32_t>(0x80020009);
constexpr int32_t kENOMEM = static_cast<int32_t>(0x8002000C);
constexpr int32_t kENOSYS = static_cast<int32_t>(0x8002003A);
constexpr int32_t kEACCES = static_cast<int32_t>(0x8002000D);
constexpr int32_t kEEXIST = static_cast<int32_t>(0x80020011);

int32_t ErrnoToKernel(int e) {
  switch (e) {
    case 0: return kOk;
    case ENOENT: return kENOENT;
    case EBADF: return kEBADF;
    case EINVAL: return kEINVAL;
    case ENOMEM: return kENOMEM;
    case EACCES: return kEACCES;
    case EEXIST: return kEEXIST;
    case EBUSY: return kEBUSY;
    case EAGAIN: return kEAGAIN;
    case ESRCH: return kESRCH;
    case ENOSYS: return kENOSYS;
    default: return static_cast<int32_t>(0x80020000u | static_cast<uint32_t>(e));
  }
}

// ---------------------------------------------------------------------------
// 时间
// ---------------------------------------------------------------------------
using Clock = std::chrono::steady_clock;

int64_t NowUsec() {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch())
      .count();
}

// 把 guest 的 SceKernelUseconds 超时（相对，0 表示不等待）转成绝对时间点。
// 返回 false 表示"无限等待"。
bool DeadlineFrom(int64_t usec, Clock::time_point* out) {
  if (usec == 0) return false;
  *out = Clock::now() + std::chrono::microseconds(usec);
  return true;
}

// ---------------------------------------------------------------------------
// 信号量
// ---------------------------------------------------------------------------
struct Sema {
  std::mutex mu;
  std::condition_variable cv;
  int32_t count = 0;
  int32_t max = 0;
  int32_t waiters = 0;
};

std::mutex g_obj_mu;
std::unordered_map<int32_t, std::unique_ptr<Sema>> g_semas;
std::unordered_map<int32_t, std::unique_ptr<struct EventFlag>> g_flags;
std::unordered_map<int32_t, std::unique_ptr<struct Equeue>> g_equeues;
int32_t g_next_id = 0x100;

int32_t NewId() {
  return ++g_next_id;
}

Sema* FindSema(int32_t id) {
  auto it = g_semas.find(id);
  return it == g_semas.end() ? nullptr : it->second.get();
}

// ---------------------------------------------------------------------------
// 事件标志
// ---------------------------------------------------------------------------
struct EventFlag {
  std::mutex mu;
  std::condition_variable cv;
  uint64_t bits = 0;
};

// 等待模式（SceKernelEventFlagWaitMode）
enum { kWaitAnd = 1, kWaitOr = 2, kWaitClearAll = 0x10, kWaitClearPat = 0x20 };

EventFlag* FindFlag(int32_t id) {
  auto it = g_flags.find(id);
  return it == g_flags.end() ? nullptr : it->second.get();
}

// ---------------------------------------------------------------------------
// 事件队列（equeue）
// ---------------------------------------------------------------------------
struct KernelEvent {
  uintptr_t ident = 0;
  int16_t filter = 0;
  uint16_t flags = 0;
  uint32_t fflags = 0;
  int64_t data = 0;
};

struct Equeue {
  std::mutex mu;
  std::condition_variable cv;
  std::deque<KernelEvent> events;
};

Equeue* FindEqueue(int32_t id) {
  auto it = g_equeues.find(id);
  return it == g_equeues.end() ? nullptr : it->second.get();
}

// ---------------------------------------------------------------------------
// 直接内存（phys 地址 → 宿主映射）
// ---------------------------------------------------------------------------
struct DirectMapping {
  uint64_t phys = 0;
  uint64_t size = 0;
  void* host = nullptr;
};

std::mutex g_dmem_mu;
std::vector<DirectMapping> g_dmem;
uint64_t g_dmem_next = 0x10000000;  // 1MB 对齐的伪物理地址起点
constexpr uint64_t kDirectMemorySize = 0x40000000;  // 1 GiB（PS4 直连内存窗口）

// ---------------------------------------------------------------------------
// 线程属性（guest 侧 pthread_attr_t 只当不透明缓冲，这里记 stacksize）
// ---------------------------------------------------------------------------
std::mutex g_attr_mu;
std::unordered_map<uint64_t, uint64_t> g_attr_stacksize;

// ---------------------------------------------------------------------------
// TLS / errno
// ---------------------------------------------------------------------------
constexpr size_t kTlsSlotSize = 64 * 1024;
constexpr size_t kTlsSlots = 64;
thread_local uint8_t t_tls[kTlsSlots][kTlsSlotSize];
thread_local int t_errno = 0;

}  // namespace

size_t RegisterKernelDivaxHle(HleWire& wire) {
  Registrar r(wire, "libkernel");

  // ── 信号量 ────────────────────────────────────────────────────────────────
  r.Add("188x57JYp0g", "sceKernelCreateSema", [](const uint64_t* a, unsigned) -> uint64_t {
    // (name, attr, initCount, maxCount, opt)
    const int32_t init = AsI32(a[2]);
    const int32_t max = AsI32(a[3]);
    if (init < 0 || max <= 0 || init > max) return Error(kEINVAL);
    auto s = std::make_unique<Sema>();
    s->count = init;
    s->max = max;
    std::lock_guard<std::mutex> lk(g_obj_mu);
    const int32_t id = NewId();
    g_semas[id] = std::move(s);
    return static_cast<uint64_t>(id);
  });

  r.Add("R1Jvn8bSCW8", "sceKernelDeleteSema", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_obj_mu);
    return g_semas.erase(AsI32(a[0])) ? Error(kOk) : Error(kESRCH);
  });

  r.Add("4czppHBiriw", "sceKernelSignalSema", [](const uint64_t* a, unsigned) -> uint64_t {
    Sema* s = nullptr;
    {
      std::lock_guard<std::mutex> lk(g_obj_mu);
      s = FindSema(AsI32(a[0]));
    }
    if (!s) return Error(kESRCH);
    const int32_t n = AsI32(a[1]);
    std::lock_guard<std::mutex> lk(s->mu);
    if (n <= 0) return Error(kEINVAL);
    if (s->count + n > s->max) return Error(kEAGAIN);
    s->count += n;
    s->cv.notify_all();
    return Error(kOk);
  });

  r.Add("Zxa0VhQVTsk", "sceKernelWaitSema", [](const uint64_t* a, unsigned) -> uint64_t {
    Sema* s = nullptr;
    {
      std::lock_guard<std::mutex> lk(g_obj_mu);
      s = FindSema(AsI32(a[0]));
    }
    if (!s) return Error(kESRCH);
    const int32_t need = AsI32(a[1]);
    if (need <= 0) return Error(kEINVAL);
    // timeout 是微秒**值**：0 表示一直等（PS4 SDK 语义），其余按超时处理
    const int64_t usec = static_cast<int64_t>(a[2]);
    Clock::time_point deadline;
    const bool timed = DeadlineFrom(usec, &deadline);
    std::unique_lock<std::mutex> lk(s->mu);
    auto ready = [&] { return s->count >= need; };
    bool ok;
    if (timed) {
      ok = s->cv.wait_until(lk, deadline, ready);
    } else {
      s->cv.wait(lk, ready);
      ok = true;
    }
    if (!ok) return Error(kETIMEDOUT);
    s->count -= need;
    return Error(kOk);
  });

  // ── 事件标志 ──────────────────────────────────────────────────────────────
  r.Add("BpFoboUJoZU", "sceKernelCreateEventFlag", [](const uint64_t* a, unsigned) -> uint64_t {
    // (name, attr, initBits, opt)
    auto f = std::make_unique<EventFlag>();
    f->bits = a[2];
    std::lock_guard<std::mutex> lk(g_obj_mu);
    const int32_t id = NewId();
    g_flags[id] = std::move(f);
    return static_cast<uint64_t>(id);
  });

  r.Add("8mql9OcQnd4", "sceKernelDeleteEventFlag", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_obj_mu);
    return g_flags.erase(AsI32(a[0])) ? Error(kOk) : Error(kESRCH);
  });

  r.Add("IOnSvHzqu6A", "sceKernelSetEventFlag", [](const uint64_t* a, unsigned) -> uint64_t {
    EventFlag* f = nullptr;
    {
      std::lock_guard<std::mutex> lk(g_obj_mu);
      f = FindFlag(AsI32(a[0]));
    }
    if (!f) return Error(kESRCH);
    std::lock_guard<std::mutex> lk(f->mu);
    f->bits |= a[1];
    f->cv.notify_all();
    return Error(kOk);
  });

  r.Add("JTvBflhYazQ", "sceKernelWaitEventFlag", [](const uint64_t* a, unsigned) -> uint64_t {
    // (efId, bits, waitMode, outBits*, timeout*)
    EventFlag* f = nullptr;
    {
      std::lock_guard<std::mutex> lk(g_obj_mu);
      f = FindFlag(AsI32(a[0]));
    }
    if (!f) return Error(kESRCH);
    const uint64_t want = a[1];
    const uint32_t mode = AsU32(a[2]);
    if (want == 0 || (mode & 0xF) == 0) return Error(kEINVAL);
    const bool wait_or = (mode & 0xF) == kWaitOr;
    // 超时是**指针**：NULL = 无限等待，指向 0 = 只轮询一次
    const bool has_timeout = a[4] != 0;
    const int64_t usec = has_timeout ? static_cast<int64_t>(Load<uint64_t>(a[4])) : -1;

    std::unique_lock<std::mutex> lk(f->mu);
    auto ready = [&] {
      const uint64_t hit = f->bits & want;
      return wait_or ? hit != 0 : hit == want;
    };
    bool ok = true;
    if (!ready()) {
      if (!has_timeout) {
        f->cv.wait(lk, ready);
      } else if (usec <= 0) {
        ok = false;  // 轮询：没命中就立刻超时
      } else {
        ok = f->cv.wait_for(lk, std::chrono::microseconds(usec), ready);
      }
    }
    if (!ok) return Error(kETIMEDOUT);
    const uint64_t hit = f->bits & want;
    if (mode & kWaitClearPat) f->bits &= ~want;
    else if (mode & kWaitClearAll) f->bits = 0;
    if (a[3]) Store<uint64_t>(a[3], hit);
    return Error(kOk);
  });

  // ── 事件队列 ──────────────────────────────────────────────────────────────
  r.Add("D0OdFMjp46I", "sceKernelCreateEqueue", [](const uint64_t*, unsigned) -> uint64_t {
    auto q = std::make_unique<Equeue>();
    std::lock_guard<std::mutex> lk(g_obj_mu);
    const int32_t id = NewId();
    g_equeues[id] = std::move(q);
    return static_cast<uint64_t>(id);
  });

  r.Add("jpFjmgAC5AE", "sceKernelDeleteEqueue", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_obj_mu);
    return g_equeues.erase(AsI32(a[0])) ? Error(kOk) : Error(kESRCH);
  });

  r.Add("fzyMKs9kim0", "sceKernelWaitEqueue", [](const uint64_t* a, unsigned) -> uint64_t {
    // (eq, SceKernelEvent* ev, int num, int* outNum, useconds* timeout)
    Equeue* q = nullptr;
    {
      std::lock_guard<std::mutex> lk(g_obj_mu);
      q = FindEqueue(AsI32(a[0]));
    }
    if (!q) return Error(kESRCH);
    const int32_t num = AsI32(a[2]);
    if (num <= 0) return Error(kEINVAL);
    const bool has_timeout = a[4] != 0;
    const int64_t usec = has_timeout ? static_cast<int64_t>(Load<uint64_t>(a[4])) : -1;

    std::unique_lock<std::mutex> lk(q->mu);
    auto ready = [&] { return !q->events.empty(); };
    bool ok = true;
    if (!ready()) {
      if (!has_timeout) {
        q->cv.wait(lk, ready);
      } else if (usec <= 0) {
        ok = false;
      } else {
        ok = q->cv.wait_for(lk, std::chrono::microseconds(usec), ready);
      }
    }
    if (!ok) return Error(kETIMEDOUT);
    // SceKernelEvent 布局：ident(8) filter(2) flags(2) fflags(4) data(8) = 24 字节
    int32_t taken = 0;
    while (taken < num && !q->events.empty()) {
      const KernelEvent& e = q->events.front();
      const uint64_t base = a[1] + static_cast<uint64_t>(taken) * 24;
      Store<uint64_t>(base + 0, static_cast<uint64_t>(e.ident));
      Store<int16_t>(base + 8, e.filter);
      Store<uint16_t>(base + 10, e.flags);
      Store<uint32_t>(base + 12, e.fflags);
      Store<int64_t>(base + 16, e.data);
      q->events.pop_front();
      ++taken;
    }
    if (a[3]) Store<int32_t>(a[3], taken);
    return Error(kOk);
  });

  // ── 直接内存 ──────────────────────────────────────────────────────────────
  r.Add("pO96TwzOm5E", "sceKernelGetDirectMemorySize", [](const uint64_t*, unsigned) -> uint64_t {
    return kDirectMemorySize;
  });

  r.Add("rTXw65xmLIA", "sceKernelAllocateDirectMemory", [](const uint64_t* a, unsigned) -> uint64_t {
    // (searchStart, searchEnd, len, alignment, memoryType, physAddrOut*)
    const uint64_t len = a[2];
    const uint64_t align = a[3] ? a[3] : 0x1000;
    if (len == 0) return Error(kEINVAL);
    void* host = ::mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (host == MAP_FAILED) return Error(kENOMEM);
    std::lock_guard<std::mutex> lk(g_dmem_mu);
    uint64_t phys = (g_dmem_next + align - 1) & ~(align - 1);
    g_dmem_next = phys + len;
    g_dmem.push_back({phys, len, host});
    if (a[5]) Store<uint64_t>(a[5], phys);
    return Error(kOk);
  });

  r.Add("L-Q3LEjIbgA", "sceKernelMapDirectMemory", [](const uint64_t* a, unsigned) -> uint64_t {
    // (void** addr, len, prot, flags, physAddr, alignment)
    const uint64_t len = a[1];
    const uint64_t phys = a[4];
    void* host = nullptr;
    {
      std::lock_guard<std::mutex> lk(g_dmem_mu);
      for (const auto& m : g_dmem) {
        if (m.phys == phys) {
          host = m.host;
          break;
        }
      }
    }
    if (!host) return Error(kEINVAL);
    // guest 指针恒等映射：直接把宿主地址交给 guest。
    if (a[0]) Store<uint64_t>(a[0], reinterpret_cast<uint64_t>(host));
    (void)len;
    return Error(kOk);
  });

  r.Add("MBuItvba6z8", "sceKernelReleaseDirectMemory", [](const uint64_t* a, unsigned) -> uint64_t {
    const uint64_t phys = a[0];
    std::lock_guard<std::mutex> lk(g_dmem_mu);
    for (auto it = g_dmem.begin(); it != g_dmem.end(); ++it) {
      if (it->phys == phys) {
        ::munmap(it->host, it->size);
        g_dmem.erase(it);
        return Error(kOk);
      }
    }
    return Error(kEINVAL);
  });

  r.Add("cQke9UuBQOk", "sceKernelMunmap", [](const uint64_t* a, unsigned) -> uint64_t {
    // (addr, len)：直接内存映射由 ReleaseDirectMemory 释放，这里只接受已登记的宿主映射。
    void* p = reinterpret_cast<void*>(a[0]);
    if (!p) return Error(kEINVAL);
    {
      std::lock_guard<std::mutex> lk(g_dmem_mu);
      for (const auto& m : g_dmem) {
        if (m.host == p) return Error(kOk);  // 交给 ReleaseDirectMemory
      }
    }
    return ::munmap(p, a[1]) == 0 ? Error(kOk) : Error(kEINVAL);
  });

  // ── 文件 ──────────────────────────────────────────────────────────────────
  // 路径经 Fios 挂载表翻译，和 libSceFios2 看到的文件系统一致。
  r.Add("1G3lF1Gg1k8", "sceKernelOpen", [](const uint64_t* a, unsigned) -> uint64_t {
    const std::string host = DivaxFiosMapPath(ReadStr(a[0]));
    int flags = 0;
    const uint32_t gf = AsU32(a[1]);
    const bool wr = (gf & 0x3) != 0 || (gf & 0x200) != 0;  // O_WRONLY/O_RDWR/CREAT
    if (wr) flags |= O_RDWR;
    else flags |= O_RDONLY;
    if (gf & 0x200) flags |= O_CREAT;
    if (gf & 0x400) flags |= O_TRUNC;
    const int fd = ::open(host.c_str(), flags, AsU32(a[2]) ? AsU32(a[2]) : 0644);
    return fd >= 0 ? static_cast<uint64_t>(fd) : Error(ErrnoToKernel(errno));
  });

  r.Add("UK2Tl2DWUns", "sceKernelClose", [](const uint64_t* a, unsigned) -> uint64_t {
    return ::close(AsI32(a[0])) == 0 ? Error(kOk) : Error(kEBADF);
  });

  r.Add("Cg4srZ6TKbU", "sceKernelRead", [](const uint64_t* a, unsigned) -> uint64_t {
    const ssize_t n = ::read(AsI32(a[0]), reinterpret_cast<void*>(a[1]), static_cast<size_t>(a[2]));
    return n >= 0 ? static_cast<uint64_t>(n) : Error(ErrnoToKernel(errno));
  });

  r.Add("4wSze92BhLI", "sceKernelWrite", [](const uint64_t* a, unsigned) -> uint64_t {
    const ssize_t n = ::write(AsI32(a[0]), reinterpret_cast<const void*>(a[1]), static_cast<size_t>(a[2]));
    return n >= 0 ? static_cast<uint64_t>(n) : Error(ErrnoToKernel(errno));
  });

  r.Add("eV9wAD2riIA", "sceKernelStat", [](const uint64_t* a, unsigned) -> uint64_t {
    // (path, SceKernelStat*)：布局与宿主 struct stat 不同，逐字段填关键项。
    const std::string host = DivaxFiosMapPath(ReadStr(a[0]));
    struct stat st{};
    if (::stat(host.c_str(), &st) != 0) return Error(ErrnoToKernel(errno));
    if (a[1]) {
      // SceKernelStat：st_mode(2) st_ino(2) st_dev(4) st_nlink(2) ... st_size@0x28
      ZeroBytes(a[1], 0x78);
      Store<uint16_t>(a[1] + 0x00, static_cast<uint16_t>(st.st_mode));
      Store<uint32_t>(a[1] + 0x04, static_cast<uint32_t>(st.st_dev));
      Store<uint32_t>(a[1] + 0x08, static_cast<uint32_t>(st.st_ino));
      Store<uint16_t>(a[1] + 0x0C, static_cast<uint16_t>(st.st_nlink));
      Store<uint32_t>(a[1] + 0x10, static_cast<uint32_t>(st.st_uid));
      Store<uint32_t>(a[1] + 0x14, static_cast<uint32_t>(st.st_gid));
      Store<uint64_t>(a[1] + 0x20, static_cast<uint64_t>(st.st_size));
      Store<int64_t>(a[1] + 0x38, static_cast<int64_t>(st.st_atime));
      Store<int64_t>(a[1] + 0x40, static_cast<int64_t>(st.st_mtime));
    }
    return Error(kOk);
  });

  r.Add("j2AIqSqJP0w", "sceKernelGetdents", [](const uint64_t* a, unsigned) -> uint64_t {
    // (fd, buf, nbytes)：按 SceKernelDirent（d_fileno@0, d_reclen@4, d_type@6,
    // d_namlen@7, d_name@8）打包。
    const int fd = AsI32(a[0]);
    const int host_fd = ::dup(fd);
    if (host_fd < 0) return Error(kEBADF);
    DIR* d = ::fdopendir(host_fd);
    if (!d) {
      ::close(host_fd);
      return Error(ErrnoToKernel(errno));
    }
    // 目录流位置由 fd 偏移维持：跳过已读条目以支持多次调用。
    const off_t skip = ::lseek(fd, 0, SEEK_CUR);
    uint64_t written = 0;
    const uint64_t cap = a[2];
    off_t seen = 0;
    while (dirent* e = ::readdir(d)) {
      if (seen++ < skip) continue;
      const size_t namelen = std::strlen(e->d_name);
      const size_t reclen = (8 + namelen + 1 + 3) & ~size_t(3);
      if (written + reclen > cap) break;
      const uint64_t base = a[1] + written;
      ZeroBytes(base, reclen);
      Store<uint32_t>(base + 0, static_cast<uint32_t>(e->d_ino));
      Store<uint16_t>(base + 4, static_cast<uint16_t>(reclen));
      Store<uint8_t>(base + 6, e->d_type == DT_DIR ? 4 : 8);
      Store<uint8_t>(base + 7, static_cast<uint8_t>(namelen));
      StoreBytes(base + 8, e->d_name, namelen + 1);
      written += reclen;
      ::lseek(fd, seen, SEEK_CUR);
    }
    ::closedir(d);
    return written;
  });

  // ── 时间 / 进程 ───────────────────────────────────────────────────────────
  r.Add("1jfXLRVzisc", "sceKernelUsleep", [](const uint64_t* a, unsigned) -> uint64_t {
    const uint32_t usec = AsU32(a[0]);
    std::this_thread::sleep_for(std::chrono::microseconds(usec));
    return Error(kOk);
  });

  r.Add("4J2sUJmuHZQ", "sceKernelGetProcessTime", [](const uint64_t*, unsigned) -> uint64_t {
    return static_cast<uint64_t>(NowUsec());
  });

  r.Add("fgxnMeTNUtY", "sceKernelGetProcessTimeCounter", [](const uint64_t*, unsigned) -> uint64_t {
    // 计数器单位是 CPU 周期量级；按 1µs = 1 tick 的等价刻度返回，差值语义仍成立。
    return static_cast<uint64_t>(NowUsec());
  });

  r.Add("WslcK1FQcGI", "sceKernelIsNeoMode", [](const uint64_t*, unsigned) -> uint64_t {
    return 1;  // 按 PS4 Pro 报告：DIVA X 在高画质档需要它
  });

  // ── 模块 ──────────────────────────────────────────────────────────────────
  r.Add("wzvqT4UqKX8", "sceKernelLoadStartModule", [](const uint64_t* a, unsigned) -> uint64_t {
    // (path, args, argSize, flags, pRes, pOpt)：随附 PRX 由 runtime 的加载器处理，
    // 这里返回"模块句柄 1"表示成功，避免启动期因缺失而中断。
    (void)a;
    static int32_t handle = 0;
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&handle));
  });

  r.Add("QKd0qM58Qes", "sceKernelStopUnloadModule", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });

  // ── 线程 ──────────────────────────────────────────────────────────────────
  r.Add("3PtV6p3QNX4", "posix_pthread_equal", [](const uint64_t* a, unsigned) -> uint64_t {
    return a[0] == a[1] ? 1 : 0;
  });

  r.Add("aI+OeCz8xrQ", "posix_pthread_self", [](const uint64_t*, unsigned) -> uint64_t {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(pthread_self()));
  });

  r.Add("nsYoNRywwNg", "posix_pthread_attr_init", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[0]) ZeroBytes(a[0], 0x40);
    std::lock_guard<std::mutex> lk(g_attr_mu);
    g_attr_stacksize[a[0]] = 0;
    return Error(kOk);
  });

  r.Add("62KCwEMmzcM", "posix_pthread_attr_destroy", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_attr_mu);
    g_attr_stacksize.erase(a[0]);
    return Error(kOk);
  });

  r.Add("UTXzJbWhhTE", "posix_pthread_attr_setstacksize", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[1] < 0x4000) return Error(kEINVAL);
    std::lock_guard<std::mutex> lk(g_attr_mu);
    g_attr_stacksize[a[0]] = a[1];
    return Error(kOk);
  });

  r.Add("3qxgM4ezETA", "scePthreadAttrSetaffinity", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);  // 亲和性对宿主线程无意义，接受即可
  });

  r.Add("6UgtwV+0zb4", "posix_pthread_create_name_np",
        [](const uint64_t* a, unsigned) -> uint64_t {
          // (pthread_t* thread, attr, entry, arg, const char* name)
          // posix_backing 返回 POSIX errno(22)，libkernel 侧要换成 SCE_KERNEL_ERROR_*
          return posix_backing::ThreadCreate(a[0], a[2], a[3],
                                             reinterpret_cast<const char*>(a[4])) == 0
                     ? Error(kOk)
                     : Error(kEINVAL);
        });

  r.Add("onNY9Byn-W8", "posix_pthread_join", [](const uint64_t* a, unsigned) -> uint64_t {
    return posix_backing::ThreadJoin(a[0], a[1]) == 0 ? Error(kOk) : Error(kEINVAL);
  });

  r.Add("4qGrR6eoP9Y", "posix_pthread_detach", [](const uint64_t* a, unsigned) -> uint64_t {
    return posix_backing::ThreadDetach(a[0]) == 0 ? Error(kOk) : Error(kEINVAL);
  });

  r.Add("T72hz6ffq08", "posix_pthread_yield", [](const uint64_t*, unsigned) -> uint64_t {
    sched_yield();
    return Error(kOk);
  });

  r.Add("3kg7rT0NQIs", "posix_pthread_exit", [](const uint64_t*, unsigned) -> uint64_t {
    // guest 线程退出：抛出宿主异常会被 std::thread 的 catch 捕获，这里用 pthread_exit
    // 语义（结束当前线程）实现，不返回。
    pthread_exit(nullptr);
    return Error(kOk);
  });

  r.Add("W0Hpm2X0uPE", "posix_pthread_setprio", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);  // 优先级不映射到宿主调度器
  });

  r.Add("cmo1RIYva9o", "scePthreadMutexInit", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return Error(kEINVAL);
    posix_backing::Mutex(a[0]);
    return Error(kOk);
  });

  r.Add("2Of0f+3mhhE", "posix_pthread_mutex_destroy", [](const uint64_t* a, unsigned) -> uint64_t {
    posix_backing::ReleaseMutex(a[0]);
    return Error(kOk);
  });

  r.Add("9UK1vLZQft4", "posix_pthread_mutex_lock", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return Error(kEINVAL);
    return pthread_mutex_lock(posix_backing::Mutex(a[0])) == 0 ? Error(kOk) : Error(kEINVAL);
  });

  r.Add("tn3VlD0hG60", "posix_pthread_mutex_unlock", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return Error(kEINVAL);
    return pthread_mutex_unlock(posix_backing::Mutex(a[0])) == 0 ? Error(kOk) : Error(kEINVAL);
  });

  r.Add("2Tb92quprl0", "scePthreadCondInit", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return Error(kEINVAL);
    posix_backing::Cond(a[0]);
    return Error(kOk);
  });

  r.Add("WKAXJ4XBPQ4", "posix_pthread_cond_wait", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0] || !a[1]) return Error(kEINVAL);
    return pthread_cond_wait(posix_backing::Cond(a[0]), posix_backing::Mutex(a[1])) == 0
               ? Error(kOk)
               : Error(kEINVAL);
  });

  // ── 其它 ──────────────────────────────────────────────────────────────────
  r.Add("Ou3iL1abvng", "stack_chk_fail", [](const uint64_t*, unsigned) -> uint64_t {
    std::fprintf(stderr, "[HLE] __stack_chk_fail: guest 栈保护被触发\n");
    return 0;  // 不 abort：让日志暴露问题，但不炸掉整个进程
  });

  r.Add("vNe1w4diLCs", "TlsGetAddr", [](const uint64_t* a, unsigned) -> uint64_t {
    // (tls_index)：index = (module << 16) | offset。用宿主 thread_local 块模拟。
    const uint32_t index = AsU32(a[0]);
    const uint32_t slot = (index >> 16) % kTlsSlots;
    const uint32_t off = index & 0xFFFF;
    if (off >= kTlsSlotSize) return 0;
    return reinterpret_cast<uint64_t>(&t_tls[slot][off]);
  });

  r.Add("9BcDykPmo1I", "__Error", [](const uint64_t*, unsigned) -> uint64_t {
    return reinterpret_cast<uint64_t>(&t_errno);
  });

  return r.count();
}

// ---------------------------------------------------------------------------
// 测试与诊断接口
// ---------------------------------------------------------------------------
size_t DivaxKernelLiveObjects() {
  std::lock_guard<std::mutex> lk(g_obj_mu);
  return g_semas.size() + g_flags.size() + g_equeues.size();
}

void DivaxKernelPushEvent(int32_t equeue_id, const DivaxKernelEvent& ev) {
  Equeue* q = nullptr;
  {
    std::lock_guard<std::mutex> lk(g_obj_mu);
    q = FindEqueue(equeue_id);
  }
  if (!q) return;
  std::lock_guard<std::mutex> lk(q->mu);
  q->events.push_back({ev.ident, ev.filter, ev.flags, ev.fflags, ev.data});
  q->cv.notify_all();
}

size_t DivaxKernelDirectMemoryBlocks() {
  std::lock_guard<std::mutex> lk(g_dmem_mu);
  return g_dmem.size();
}

void DivaxKernelReset() {
  {
    std::lock_guard<std::mutex> lk(g_obj_mu);
    g_semas.clear();
    g_flags.clear();
    g_equeues.clear();
  }
  std::lock_guard<std::mutex> lk(g_dmem_mu);
  for (auto& m : g_dmem) ::munmap(m.host, m.size);
  g_dmem.clear();
  g_dmem_next = 0x10000000;
}

}  // namespace divaft
