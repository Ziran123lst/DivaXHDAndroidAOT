// divax-port — HLE 模块共用工具（guest 指针访问、错误码、注册计数）
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

namespace divaft {

// PS4 错误码：32 位有符号，返回时按 64 位符号扩展（RAX 高 32 位全 1）。
inline uint64_t Error(int32_t code) {
  return static_cast<uint64_t>(static_cast<int64_t>(code));
}

// guest 指针恒等映射：a[i] 就是真实宿主地址，可直接解引用。
// 用逐字节 volatile 拷贝而不是 memcpy：既避开编译器对"可能为空的指针"的越界告警，
// 也允许 guest 传非对齐地址（PS4 侧结构体常按 4 字节对齐打包）。
// 空指针：读返回 0，写静默丢弃（调用方应先判空）。
inline void StoreBytes(uint64_t addr, const void* src, size_t n) {
  if (!addr || !src || !n) return;
  auto* dst = reinterpret_cast<volatile uint8_t*>(static_cast<uintptr_t>(addr));
  const auto* s = static_cast<const uint8_t*>(src);
  for (size_t i = 0; i < n; ++i) dst[i] = s[i];
}

inline void LoadBytes(uint64_t addr, void* dst, size_t n) {
  if (!addr || !dst || !n) return;
  const auto* src = reinterpret_cast<const volatile uint8_t*>(static_cast<uintptr_t>(addr));
  auto* d = static_cast<uint8_t*>(dst);
  for (size_t i = 0; i < n; ++i) d[i] = src[i];
}

template <typename T>
inline T Load(uint64_t addr) {
  T v{};
  LoadBytes(addr, &v, sizeof(T));
  return v;
}

template <typename T>
inline void Store(uint64_t addr, const T& v) {
  StoreBytes(addr, &v, sizeof(T));
}

inline void ZeroBytes(uint64_t addr, size_t n) {
  if (!addr || !n) return;
  auto* dst = reinterpret_cast<volatile uint8_t*>(static_cast<uintptr_t>(addr));
  for (size_t i = 0; i < n; ++i) dst[i] = 0;
}

// 注册助手：统一 lib 名并累计条数。
class Registrar {
 public:
  Registrar(HleWire& wire, const char* lib) : wire_(wire), lib_(lib) {}

  template <typename F>
  void Add(const char* nid, const char* name, F&& fn) {
    wire_.Register(nid, lib_, name, HleFn(std::forward<F>(fn)));
    ++count_;
  }

  template <typename F>
  void AddExt(const char* nid, const char* name, F&& fn) {
    wire_.RegisterExt(nid, lib_, name, HostFn(std::forward<F>(fn)));
    ++count_;
  }

  size_t count() const { return count_; }

 private:
  HleWire& wire_;
  const char* lib_;
  size_t count_ = 0;
};

// 有符号/无符号小工具
inline int32_t AsI32(uint64_t v) { return static_cast<int32_t>(v); }
inline uint32_t AsU32(uint64_t v) { return static_cast<uint32_t>(v); }

// 读 guest C 字符串（空指针返回空串）
inline std::string ReadStr(uint64_t addr) {
  if (!addr) return {};
  return std::string(reinterpret_cast<const char*>(addr));
}

}  // namespace divaft
