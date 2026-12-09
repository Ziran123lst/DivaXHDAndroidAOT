// divax-port — guest 函数回调钩子的实现（单指针，无锁：注入发生在启动期）
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_guest_call.h"

#include <atomic>

namespace divaft {
namespace {
std::atomic<DivaxGuestInvoke> g_invoke{nullptr};
}

void DivaxSetGuestInvoke(DivaxGuestInvoke fn) {
  g_invoke.store(fn, std::memory_order_release);
}

uint64_t DivaxInvokeGuest(uint64_t fn, const uint64_t* args, unsigned count) {
  const auto hook = g_invoke.load(std::memory_order_acquire);
  if (!hook || !fn) return 0;
  return hook(fn, args, count);
}

bool DivaxHasGuestInvoke() {
  return g_invoke.load(std::memory_order_acquire) != nullptr;
}

}  // namespace divaft
