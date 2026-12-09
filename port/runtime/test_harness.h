// 新增 HLE 测试共用的最小脚手架（避免每个测试重复写 CHECK/Call）
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <type_traits>
#include <string>

namespace divax_test {

inline int g_failures = 0;
inline int g_checks = 0;

inline void CheckImpl(bool ok, const char* expr, int line) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("  FAIL: %d: %s\n", line, expr);
  } else {
    std::printf("  ok:   %s\n", expr);
  }
}

#define CHECK(...) ::divax_test::CheckImpl((__VA_ARGS__), #__VA_ARGS__, __LINE__)

inline uint64_t Ptr(const void* p) { return reinterpret_cast<uint64_t>(p); }

// guest 的 float 参在 XMM 槽里是**位模式**，不是 double 数值：
// 用这两个函数构造原始位模式，配合 CallRawFp 调用。
inline uint64_t FloatBits(float f) {
  uint32_t b;
  std::memcpy(&b, &f, sizeof(b));
  return b;
}
inline uint64_t DoubleBits(double d) {
  uint64_t b;
  std::memcpy(&b, &d, sizeof(b));
  return b;
}

// PS4 错误码按 int32 符号扩展到 64 位（0x8002003C → 0xFFFFFFFF8002003C）
inline uint64_t Err(uint32_t code) {
  return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(code)));
}

template <typename T>
inline T Read(const void* p) {
  T v;
  std::memcpy(&v, p, sizeof(T));
  return v;
}

// 整数参数包装。直接写 std::initializer_list<uint64_t> 时，
// `{handle, Ptr(p)}`（handle 是 int32_t）在列表初始化里属于窄化转换，
// -Werror 会直接编译失败；用带模板构造的 Arg 承接，调用点仍可写自然形式。
struct Arg {
  uint64_t v = 0;
  template <typename T>
    requires std::is_integral_v<T>
  Arg(T x) : v(static_cast<uint64_t>(x)) {}
};

// 调用 HLE：整数参补齐到 16 个槽位，浮点参单独传。
class Caller {
 public:
  explicit Caller(divaft::HleWire& wire) : wire_(wire) {}

  uint64_t Call(const char* nid, std::initializer_list<Arg> args) {
    return CallFp(nid, args, {}, nullptr);
  }

  // 直接给 XMM 槽的原始位模式（模拟 guest 传 float 的情形）
  uint64_t CallRawFp(const char* nid, std::initializer_list<Arg> args,
                     std::initializer_list<uint64_t> fp_bits, divaft::HleReturn* ret = nullptr) {
    std::array<double, 8> f{};
    unsigned j = 0;
    for (uint64_t bits : fp_bits) {
      if (j < f.size()) std::memcpy(&f[j++], &bits, sizeof(bits));
    }
    const divaft::HleBinding* b = wire_.Resolve(nid);
    if (!b) {
      std::printf("  (未绑定: %s)\n", nid);
      return 0xDEAD;
    }
    std::array<uint64_t, 16> a{};
    unsigned i = 0;
    for (const Arg& v : args) {
      if (i < a.size()) a[i++] = v.v;
    }
    divaft::HleReturn local;
    return b->fn(a.data(), i, f.data(), ret ? ret : &local);
  }

  uint64_t CallFp(const char* nid, std::initializer_list<Arg> args,
                  std::initializer_list<double> fp, divaft::HleReturn* ret) {
    const divaft::HleBinding* b = wire_.Resolve(nid);
    if (!b) {
      std::printf("  (未绑定: %s)\n", nid);
      return 0xDEAD;
    }
    std::array<uint64_t, 16> a{};
    unsigned i = 0;
    for (const Arg& v : args) {
      if (i < a.size()) a[i++] = v.v;
    }
    std::array<double, 8> f{};
    unsigned j = 0;
    for (double v : fp) {
      if (j < f.size()) f[j++] = v;
    }
    divaft::HleReturn local;
    return b->fn(a.data(), i, f.data(), ret ? ret : &local);
  }

  bool Bound(const char* nid) { return wire_.Resolve(nid) != nullptr; }

 private:
  divaft::HleWire& wire_;
};

inline int Summary(const char* name) {
  std::printf("\n[%s] 结果: %s（%d 项断言）\n", name, g_failures ? "FAILED" : "ALL PASS", g_checks);
  return g_failures ? 1 : 0;
}

}  // namespace divax_test
