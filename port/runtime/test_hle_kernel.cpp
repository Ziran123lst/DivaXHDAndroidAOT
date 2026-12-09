// libkernel HLE 单元测试：信号量 / 事件标志 / 事件队列 / 直接内存 / 文件 / 线程
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_kernel_divax.h"

#include "divaft/divax_guest_call.h"
#include "divaft/hle_fios_divax.h"
#include "divaft/hle_posix_divax.h"
#include "test_harness.h"

#include <sys/stat.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

using namespace divax_test;

namespace {

// guest 调用器桩：把 "entry" 当作整数倍率，返回 arg * entry。
uint64_t FakeInvoke(uint64_t fn, const uint64_t* args, unsigned count) {
  if (!fn) return 0;
  return fn * (count ? args[0] : 0);
}

std::string MakeTempDir() {
  char tmpl[] = "/tmp/divax-kernel-XXXXXX";
  const char* dir = ::mkdtemp(tmpl);
  return dir ? std::string(dir) : std::string();
}

}  // namespace

int main() {
  divaft::HleWire wire;
  divaft::RegisterKernelDivaxHle(wire);
  divaft::RegisterPosixDivaxHle(wire);
  Caller call(wire);
  divaft::DivaxKernelReset();

  std::printf("[注册] kernel + posix 绑定 %zu\n", wire.registered());
  CHECK(wire.registered() >= 49);
  CHECK(call.Bound("188x57JYp0g") && call.Bound("6UgtwV+0zb4") && call.Bound("vNe1w4diLCs"));

  // ── 信号量 ───────────────────────────────────────────────────────────────
  std::printf("\n[信号量]\n");
  const uint64_t sema = call.Call("188x57JYp0g", {0, 0, 1, 3, 0});
  CHECK(sema > 0 && sema < 0x1000);
  CHECK(call.Call("Zxa0VhQVTsk", {sema, 1, 0}) == 0);       // 立即拿到
  uint64_t t0 = static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count());
  CHECK(call.Call("Zxa0VhQVTsk", {sema, 1, 50000}) ==
        Err(0x8002003C));  // 超时
  uint64_t t1 = static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count());
  CHECK(t1 - t0 >= 40000);
  CHECK(call.Call("4czppHBiriw", {sema, 2}) == 0);
  CHECK(call.Call("4czppHBiriw", {sema, 5}) ==
        Err(0x80020023));  // 超过 max
  CHECK(call.Call("Zxa0VhQVTsk", {sema, 2, 0}) == 0);
  CHECK(call.Call("188x57JYp0g", {0, 0, 2, 1, 0}) ==
        Err(0x80020016));  // init > max
  CHECK(call.Call("R1Jvn8bSCW8", {sema}) == 0);
  CHECK(call.Call("R1Jvn8bSCW8", {sema}) ==
        Err(0x80020003));  // ESRCH
  CHECK(call.Call("Zxa0VhQVTsk", {sema, 1, 0}) ==
        Err(0x80020003));

  // ── 事件标志 ─────────────────────────────────────────────────────────────
  std::printf("\n[事件标志]\n");
  const uint64_t flag = call.Call("BpFoboUJoZU", {0, 0, 0, 0});
  CHECK(flag > 0);
  uint64_t out = 0;
  uint64_t poll = 0;  // 指向 0 = 轮询一次
  CHECK(call.Call("JTvBflhYazQ", {flag, 0x3, 2, Ptr(&out), Ptr(&poll)}) ==
        Err(0x8002003C));  // 轮询未命中
  CHECK(call.Call("IOnSvHzqu6A", {flag, 0x2}) == 0);
  out = 0;
  CHECK(call.Call("JTvBflhYazQ", {flag, 0x3, 2, Ptr(&out), Ptr(&poll)}) == 0);  // OR 命中
  CHECK(out == 0x2);
  // AND 模式 + 清除：需要两位都在
  CHECK(call.Call("IOnSvHzqu6A", {flag, 0x5}) == 0);
  out = 0;
  CHECK(call.Call("JTvBflhYazQ", {flag, 0x5, 1 | 0x20, Ptr(&out), Ptr(&poll)}) == 0);
  CHECK(out == 0x5);
  uint64_t timeout = 1000;
  CHECK(call.Call("JTvBflhYazQ", {flag, 0x5, 1, Ptr(&out), Ptr(&timeout)}) ==
        Err(0x8002003C));  // 已被清除
  CHECK(call.Call("8mql9OcQnd4", {flag}) == 0);

  // ── 事件队列 ─────────────────────────────────────────────────────────────
  std::printf("\n[事件队列]\n");
  const uint64_t eq = call.Call("D0OdFMjp46I", {0, 0});
  CHECK(eq > 0);
  uint8_t events[3 * 24] = {};
  int32_t got = -1;
  timeout = 1000;
  CHECK(call.Call("fzyMKs9kim0", {eq, Ptr(events), 3, Ptr(&got), Ptr(&timeout)}) ==
        Err(0x8002003C));
  divaft::DivaxKernelEvent ev{};
  ev.ident = 0x1234;
  ev.filter = 4;
  ev.fflags = 0x40;
  ev.data = 0x99;
  divaft::DivaxKernelPushEvent(static_cast<int32_t>(eq), ev);
  CHECK(call.Call("fzyMKs9kim0", {eq, Ptr(events), 3, Ptr(&got), Ptr(&timeout)}) == 0);
  CHECK(got == 1);
  CHECK(Read<uint64_t>(events + 0) == 0x1234);
  CHECK(Read<int16_t>(events + 8) == 4 && Read<uint32_t>(events + 12) == 0x40);
  CHECK(Read<int64_t>(events + 16) == 0x99);
  CHECK(call.Call("jpFjmgAC5AE", {eq}) == 0);

  // ── 直接内存 ─────────────────────────────────────────────────────────────
  std::printf("\n[直接内存]\n");
  CHECK(call.Call("pO96TwzOm5E", {}) == 0x40000000);
  uint64_t phys = 0;
  CHECK(call.Call("rTXw65xmLIA", {0, 0x40000000, 0x10000, 0x1000, 0, Ptr(&phys)}) == 0);
  CHECK(phys >= 0x10000000 && (phys & 0xFFF) == 0);
  CHECK(divaft::DivaxKernelDirectMemoryBlocks() == 1);
  uint64_t addr = 0;
  CHECK(call.Call("L-Q3LEjIbgA", {Ptr(&addr), 0x10000, 3, 0, phys, 0x1000}) == 0);
  CHECK(addr != 0);
  std::memset(reinterpret_cast<void*>(addr), 0x5a, 0x10000);  // 映射可用
  CHECK(Read<uint8_t>(reinterpret_cast<void*>(addr)) == 0x5a);
  CHECK(call.Call("MBuItvba6z8", {phys}) == 0);
  CHECK(divaft::DivaxKernelDirectMemoryBlocks() == 0);
  CHECK(call.Call("L-Q3LEjIbgA", {Ptr(&addr), 0x10000, 3, 0, phys, 0x1000}) ==
        Err(0x80020016));  // 已释放

  // ── 文件（经 Fios 挂载表）────────────────────────────────────────────────
  std::printf("\n[文件]\n");
  const std::string root = MakeTempDir();
  CHECK(!root.empty());
  divaft::DivaxFiosSetGameRoot(root.c_str());
  ::mkdir((root + "/data").c_str(), 0755);
  const std::string file = root + "/data/a.bin";
  FILE* f = std::fopen(file.c_str(), "wb");
  std::fwrite("hello-kernel", 1, 12, f);
  std::fclose(f);

  const uint64_t fd = call.Call("1G3lF1Gg1k8", {Ptr("/app0/data/a.bin"), 0, 0});
  CHECK(fd < 0x1000);  // 小整数 fd
  char buf[16] = {};
  CHECK(call.Call("Cg4srZ6TKbU", {fd, Ptr(buf), 5}) == 5);
  CHECK(std::strcmp(buf, "hello") == 0);
  CHECK(call.Call("UK2Tl2DWUns", {fd}) == 0);
  CHECK(call.Call("1G3lF1Gg1k8", {Ptr("/app0/data/missing.bin"), 0, 0}) ==
        Err(0x80020002));  // ENOENT

  uint8_t st[0x80] = {};
  CHECK(call.Call("eV9wAD2riIA", {Ptr("/app0/data/a.bin"), Ptr(st)}) == 0);
  CHECK(Read<uint64_t>(st + 0x20) == 12);  // st_size
  CHECK((Read<uint16_t>(st) & 0xF000) == 0x8000);  // S_IFREG

  // getdents：目录里应有 . / .. / a.bin
  const uint64_t dfd = call.Call("1G3lF1Gg1k8", {Ptr("/app0/data"), 0, 0});
  uint8_t dirents[512] = {};
  const uint64_t written = call.Call("j2AIqSqJP0w", {dfd, Ptr(dirents), sizeof(dirents)});
  CHECK(written > 0);
  bool found = false;
  for (uint64_t off = 0; off + 8 < written;) {
    const uint16_t reclen = Read<uint16_t>(dirents + off + 4);
    if (!reclen) break;
    if (std::strcmp(reinterpret_cast<char*>(dirents + off + 8), "a.bin") == 0) found = true;
    off += reclen;
  }
  CHECK(found);
  CHECK(call.Call("UK2Tl2DWUns", {dfd}) == 0);

  // ── 时间 ─────────────────────────────────────────────────────────────────
  std::printf("\n[时间]\n");
  const uint64_t p0 = call.Call("4J2sUJmuHZQ", {});
  call.Call("1jfXLRVzisc", {20000});
  const uint64_t p1 = call.Call("4J2sUJmuHZQ", {});
  CHECK(p1 > p0 && p1 - p0 >= 15000);
  CHECK(call.Call("WslcK1FQcGI", {}) == 1);

  // ── 线程（注入 guest 调用器）─────────────────────────────────────────────
  std::printf("\n[线程]\n");
  divaft::DivaxSetGuestInvoke(&FakeInvoke);
  CHECK(divaft::DivaxHasGuestInvoke());
  alignas(8) uint8_t thread_obj[0x40] = {};
  uint8_t attr[0x40] = {};
  CHECK(call.Call("nsYoNRywwNg", {Ptr(attr)}) == 0);
  CHECK(call.Call("UTXzJbWhhTE", {Ptr(attr), 0x10000}) == 0);
  CHECK(call.Call("UTXzJbWhhTE", {Ptr(attr), 0x100}) ==
        Err(0x80020016));
  CHECK(call.Call("6UgtwV+0zb4", {Ptr(thread_obj), Ptr(attr), 7, 6, Ptr("worker")}) == 0);
  uint64_t retval = 0;
  CHECK(call.Call("onNY9Byn-W8", {Ptr(thread_obj), Ptr(&retval)}) == 0);
  CHECK(retval == 42);  // 7 * 6
  CHECK(call.Call("62KCwEMmzcM", {Ptr(attr)}) == 0);
  CHECK(call.Call("onNY9Byn-W8", {Ptr(thread_obj), Ptr(&retval)}) ==
        Err(0x80020016));  // 已 join

  // 互斥量：libkernel 的 scePthreadMutexInit 与 posix 的 lock 共享同一 backing
  std::printf("\n[互斥量共享]\n");
  alignas(8) uint8_t mtx[0x40] = {};
  CHECK(call.Call("cmo1RIYva9o", {Ptr(mtx), 0}) == 0);
  CHECK(call.Call("9UK1vLZQft4", {Ptr(mtx)}) == 0);   // kernel lock
  CHECK(call.Call("tn3VlD0hG60", {Ptr(mtx)}) == 0);   // posix unlock 同一对象
  CHECK(call.Call("tn3VlD0hG60", {Ptr(mtx)}) != 0);   // 未持有时 unlock 失败
  CHECK(call.Call("2Of0f+3mhhE", {Ptr(mtx)}) == 0);

  // ── TLS / errno ──────────────────────────────────────────────────────────
  std::printf("\n[TLS 与 errno]\n");
  const uint64_t tls = call.Call("vNe1w4diLCs", {0x00010010});
  CHECK(tls != 0);
  *reinterpret_cast<uint32_t*>(tls) = 0xCAFE;
  CHECK(*reinterpret_cast<uint32_t*>(call.Call("vNe1w4diLCs", {0x00010010})) == 0xCAFE);
  const uint64_t err = call.Call("9BcDykPmo1I", {});
  CHECK(err != 0 && err == call.Call("9BcDykPmo1I", {}));
  *reinterpret_cast<int32_t*>(err) = 42;
  CHECK(*reinterpret_cast<int32_t*>(call.Call("9BcDykPmo1I", {})) == 42);

  // 模块加载：返回非零句柄（避免启动期中断）
  CHECK(call.Call("wzvqT4UqKX8", {Ptr("/app0/sce_module/libSceFios2.prx"), 0, 0, 0, 0, 0}) != 0);

  divaft::DivaxSetGuestInvoke(nullptr);
  divaft::DivaxKernelReset();
  return Summary("kernel");
}
