// libc HLE 单元测试：内存/字符串/stdio/变参格式化/数学/C++ ABI
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_libc_divax.h"

#include "divaft/divax_guest_call.h"
#include "divaft/hle_fios_divax.h"
#include "test_harness.h"

#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace divax_test;

namespace {

// HleReturn.xmm0 存的是位模式，不是数值
float AsFloat(uint64_t bits) {
  float f;
  const uint32_t lo = static_cast<uint32_t>(bits);
  std::memcpy(&f, &lo, sizeof(f));
  return f;
}

double AsDouble(uint64_t bits) {
  double d;
  std::memcpy(&d, &bits, sizeof(d));
  return d;
}

int32_t* g_sort_data = nullptr;

// qsort 比较器桩：按 int32 升序
uint64_t FakeCompare(uint64_t fn, const uint64_t* args, unsigned count) {
  (void)fn;
  if (count < 2) return 0;
  const int32_t a = *reinterpret_cast<const int32_t*>(args[0]);
  const int32_t b = *reinterpret_cast<const int32_t*>(args[1]);
  return a < b ? static_cast<uint64_t>(-1) : a > b ? 1 : 0;
}

}  // namespace

int main() {
  divaft::HleWire wire;
  divaft::RegisterLibcDivaxHle(wire);
  Caller call(wire);
  std::printf("[注册] libc 绑定 %zu\n", wire.registered());
  CHECK(wire.registered() >= 100);

  // ── 内存 ─────────────────────────────────────────────────────────────────
  std::printf("\n[内存]\n");
  const uint64_t p = call.Call("gQX+4GDQjpM", {64});
  CHECK(p != 0);
  CHECK(call.Call("Q3VBxCXhUHs", {p, Ptr("abc"), 4}) == p);
  CHECK(std::strcmp(reinterpret_cast<char*>(p), "abc") == 0);
  const uint64_t c = call.Call("2X5agFjKxMc", {4, 8});
  CHECK(c != 0 && Read<uint64_t>(reinterpret_cast<void*>(c)) == 0 && Read<uint64_t>(reinterpret_cast<void*>(c + 24)) == 0);
  const uint64_t r = call.Call("Y7aJ1uydPMo", {c, 128});
  CHECK(r != 0);
  CHECK(call.Call("tIhsqj0qsFE", {r}) == 0);
  CHECK(call.Call("tIhsqj0qsFE", {p}) == 0);

  // ── 字符串 ───────────────────────────────────────────────────────────────
  std::printf("\n[字符串]\n");
  char buf[32] = {};
  CHECK(call.Call("j4ViWNHEgww", {Ptr("hello")}) == 5);
  CHECK(call.Call("6sJWiWSRuqk", {Ptr(buf), Ptr("world"), 3}) == Ptr(buf));
  CHECK(std::strcmp(buf, "wor") == 0);
  CHECK(call.Call("Ls4tzzhimqQ", {Ptr(buf), Ptr("ld!")}) == Ptr(buf));
  CHECK(std::strcmp(buf, "world!") == 0);
  CHECK(call.Call("kiZSXIWd9vg", {Ptr(buf), Ptr("xyz")}) == Ptr(buf));
  CHECK(std::strcmp(buf, "xyz") == 0);
  CHECK(call.Call("Ovb2dSJOAuE", {Ptr("abc"), Ptr("abd")}) == Err(-1));
  CHECK(call.Call("aesyjrHVWy4", {Ptr("abc"), Ptr("abd"), 2}) == 0);
  CHECK(call.Call("8u8lPzUEq+U", {Ptr("abcdef"), static_cast<uint64_t>('d'), 6}) == Ptr("abcdef") + 3);
  CHECK(call.Call("viiwFMaNamA", {Ptr("hello world"), Ptr("wor")}) == Ptr("hello world") + 6);
  CHECK(call.Call("viiwFMaNamA", {Ptr("hello"), Ptr("zz")}) == 0);
  CHECK(call.Call("DfivPArhucg", {Ptr("abc"), Ptr("abc"), 3}) == 0);
  CHECK(call.Call("RIa6GnWp+iU", {0}) != 0);  // strerror(0) = "Success"

  // ── stdio ────────────────────────────────────────────────────────────────
  std::printf("\n[stdio]\n");
  char path[] = "/tmp/divax-libc-XXXXXX";
  const int fd = ::mkstemp(path);
  CHECK(fd >= 0);
  ::close(fd);
  const uint64_t f = call.Call("xeYO4u7uyJ0", {Ptr(path), Ptr("wb")});
  CHECK(f != 0);
  CHECK(call.Call("MpxhMh8QFro", {Ptr("0123456789"), 1, 10, f}) == 10);
  CHECK(call.Call("MUjC4lbHrK4", {f}) == 0);
  CHECK(call.Call("uodLYyUip20", {f}) == 0);

  uint64_t fp_out = 0;
  CHECK(call.Call("NL836gOLANs", {Ptr(&fp_out), Ptr(path), Ptr("rb")}) == 0);
  CHECK(fp_out != 0);
  char data[16] = {};
  CHECK(call.Call("lbB+UlZqVG0", {Ptr(data), 1, 5, fp_out}) == 5);
  CHECK(std::strcmp(data, "01234") == 0);
  CHECK(call.Call("rQFVBXp-Cxg", {fp_out, 7, 0}) == 0);  // SEEK_SET
  CHECK(call.Call("AEuF3F2f8TA", {fp_out}) == '7');
  CHECK(call.Call("Qazy8LmXTvw", {fp_out}) == 8);
  CHECK(call.Call("LxcEU+ICu8U", {fp_out}) == 0);
  int64_t pos = 0;
  CHECK(call.Call("SHlt7EhOtqA", {fp_out, Ptr(&pos)}) == 0);
  CHECK(pos == 8);
  CHECK(call.Call("7PkSz+qnTto", {fp_out, Ptr(&pos)}) == 0);
  CHECK(call.Call("AEuF3F2f8TA", {fp_out}) == '8');
  CHECK(call.Call("uodLYyUip20", {fp_out}) == 0);
  ::unlink(path);

  // ── 变参格式化 ───────────────────────────────────────────────────────────
  std::printf("\n[变参格式化]\n");
  char out[128] = {};
  // vsnprintf(buf, size, fmt, va_list)：整数参紧跟格式串
  uint64_t va[8] = {42, Ptr("str"), 7, 0, 0, 0, 0, 0};
  CHECK(call.Call("Q2V+iqvjgC0", {Ptr(out), sizeof(out), Ptr("%d/%s/%x"), Ptr(va)}) == 8);
  CHECK(std::strcmp(out, "42/str/7") == 0);
  // 浮点参从 XMM 走
  std::memset(out, 0, sizeof(out));
  uint64_t va2[8] = {3, 0, 0, 0, 0, 0, 0, 0};
  divaft::HleReturn ret;
  call.CallFp("Q2V+iqvjgC0", {Ptr(out), sizeof(out), Ptr("n=%d f=%.2f"), Ptr(va2)}, {1.5}, &ret);
  CHECK(std::strcmp(out, "n=3 f=1.50") == 0);
  // printf 返回写入长度
  CHECK(call.Call("hcuQgD53UxM", {Ptr("[libc-test] 整数=%d 字符串=%s\n"), 9, Ptr("ok")}) ==
        static_cast<uint64_t>(std::strlen("[libc-test] 整数=9 字符串=ok\n")));

  // ── 数学（float 走 XMM 低 32 位，返回值写 XMM0）──────────────────────────
  std::printf("\n[数学]\n");
  divaft::HleReturn fr;
  call.CallRawFp("Q+xU11-h0xQ", {}, {FloatBits(9.0f)}, &fr);
  CHECK(AsFloat(fr.xmm0) == 3.0f && fr.fp);
  call.CallRawFp("GAUuLKGhsCw", {}, {FloatBits(1.2f)}, &fr);
  CHECK(AsFloat(fr.xmm0) == 2.0f);
  call.CallRawFp("mKhVDmYciWA", {}, {FloatBits(1.8f)}, &fr);
  CHECK(AsFloat(fr.xmm0) == 1.0f);
  call.CallRawFp("DDHG1a6+3q0", {}, {FloatBits(2.5f)}, &fr);
  CHECK(AsFloat(fr.xmm0) == 3.0f);
  call.CallRawFp("88Vv-AzHVj8", {}, {FloatBits(7.5f), FloatBits(2.0f)}, &fr);
  CHECK(AsFloat(fr.xmm0) == 1.5f);
  call.CallRawFp("1D0H2KNjshE", {}, {FloatBits(2.0f), FloatBits(10.0f)}, &fr);
  CHECK(AsFloat(fr.xmm0) == 1024.0f);
  call.CallRawFp("pKwslsMUmSk", {}, {DoubleBits(7.5), DoubleBits(2.0)}, &fr);
  CHECK(std::fabs(AsDouble(fr.xmm0) - 1.5) < 1e-12);
  call.CallRawFp("cCXjU72Z0Ow", {}, {DoubleBits(0.0)}, &fr);
  CHECK(std::fabs(AsDouble(fr.xmm0)) < 1e-12);
  double ip = 0;
  call.CallRawFp("0WMHDb5Dt94", {Ptr(&ip)}, {DoubleBits(3.75)}, &fr);
  CHECK(ip == 3.0 && std::fabs(AsDouble(fr.xmm0) - 0.75) < 1e-12);
  divaft::HleReturn lret;
  const uint64_t quot = call.CallRawFp("gfP0im5Z3g0", {17, 5}, {}, &lret);
  CHECK(quot == 3 && lret.rdx == 2 && lret.rdx_set);

  // ── qsort（回调 guest）────────────────────────────────────────────────────
  std::printf("\n[qsort]\n");
  divaft::DivaxSetGuestInvoke(&FakeCompare);
  int32_t values[5] = {4, 1, 5, 2, 3};
  g_sort_data = values;
  CHECK(call.Call("AEJdIVZTEmo", {Ptr(values), 5, sizeof(int32_t), 1}) == 0);
  CHECK(values[0] == 1 && values[1] == 2 && values[2] == 3 && values[3] == 4 && values[4] == 5);
  divaft::DivaxSetGuestInvoke(nullptr);

  // ── 原子 ─────────────────────────────────────────────────────────────────
  std::printf("\n[原子]\n");
  uint32_t counter = 10;
  CHECK(call.Call("iPBqs+YUUFw", {Ptr(&counter), 5}) == 10);
  CHECK(counter == 15);
  CHECK(call.Call("2HnmKiLmV6s", {Ptr(&counter), 3}) == 15);
  CHECK(counter == 12);

  // ── C++ ABI ──────────────────────────────────────────────────────────────
  std::printf("\n[C++ ABI]\n");
  const uint64_t obj = call.Call("fJnpuVVBbKk", {32});
  CHECK(obj != 0);
  CHECK(call.Call("z+P+xCnWLBk", {obj}) == 0);
  const uint64_t arr = call.Call("hdm0YfMa7TQ", {16});
  CHECK(arr != 0);
  CHECK(call.Call("MLWl90SFWNE", {arr}) == 0);
  uint64_t guard = 0;
  CHECK(call.Call("3GPpjQdAMTw", {Ptr(&guard)}) == 1);   // 首次
  CHECK(call.Call("3GPpjQdAMTw", {Ptr(&guard)}) == 0);   // 已初始化
  CHECK(call.Call("9rAeANT2tyE", {Ptr(&guard)}) == 0);
  CHECK(guard == 2);
  CHECK(call.Call("eT2UsmTewbU", {}) == 0);  // _Xbad_alloc 只记录
  CHECK(call.Call("vU9svJtEnWc", {12}) == 12);

  // ── 宽字符 / 时间 ────────────────────────────────────────────────────────
  std::printf("\n[宽字符与时间]\n");
  const wchar_t w[] = L"wide";
  CHECK(call.Call("WkkeywLJcgU", {Ptr(w)}) == 4);
  wchar_t wdst[8] = {};
  CHECK(call.Call("fL3O02ypZFE", {Ptr(wdst), Ptr(w), 5}) == Ptr(wdst));
  CHECK(std::wcscmp(wdst, w) == 0);
  CHECK(call.Call("wLlFkwG9UcQ", {0}) > 1600000000);
  int64_t now = 0;
  CHECK(call.Call("wLlFkwG9UcQ", {Ptr(&now)}) == static_cast<uint64_t>(now));
  const uint64_t tm = call.Call("efhK-YSUYYQ", {Ptr(&now)});
  CHECK(tm != 0);
  CHECK(call.Call("n7AepwR0s34", {tm}) > 1600000000);

  return Summary("libc");
}
