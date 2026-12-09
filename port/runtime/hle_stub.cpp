// divax-port — 记录型占位的实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_stub.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>

namespace divaft {
namespace {

struct Entry {
  std::atomic<uint64_t> calls{0};
  std::atomic<bool> logged{false};
};

std::mutex g_mu;
std::map<std::string, std::shared_ptr<Entry>> g_entries;
std::atomic<bool> g_logging{true};

std::shared_ptr<Entry> GetEntry(const char* name) {
  const std::string key = name ? name : "(unnamed)";
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_entries.find(key);
  if (it != g_entries.end()) return it->second;
  auto e = std::make_shared<Entry>();
  g_entries.emplace(key, e);
  return e;
}

}  // namespace

HleFn RecordedStub(const char* name, uint64_t ret) {
  const auto entry = GetEntry(name);
  const std::string label = name ? name : "(unnamed)";
  return [entry, label, ret](const uint64_t*, unsigned) -> uint64_t {
    const uint64_t n = entry->calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1 && g_logging.load(std::memory_order_relaxed)) {
      std::fprintf(stderr, "[HLE] 记录型占位首次调用: %s → 0x%llx\n", label.c_str(),
                   static_cast<unsigned long long>(ret));
    }
    return ret;
  };
}

HleFn RecordedStubTrace(const char* name, uint64_t ret) {
  const auto entry = GetEntry(name);
  const std::string label = name ? name : "(unnamed)";
  return [entry, label, ret](const uint64_t* a, unsigned count) -> uint64_t {
    const uint64_t n = entry->calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1 && g_logging.load(std::memory_order_relaxed)) {
      std::fprintf(stderr, "[HLE] 记录型占位首次调用: %s(argc=%u) args=0x%llx,0x%llx,0x%llx,0x%llx\n",
                   label.c_str(), count,
                   static_cast<unsigned long long>(count > 0 ? a[0] : 0),
                   static_cast<unsigned long long>(count > 1 ? a[1] : 0),
                   static_cast<unsigned long long>(count > 2 ? a[2] : 0),
                   static_cast<unsigned long long>(count > 3 ? a[3] : 0));
    }
    return ret;
  };
}

std::vector<DivaxStubStat> DivaxStubStats() {
  std::vector<DivaxStubStat> out;
  std::lock_guard<std::mutex> lk(g_mu);
  out.reserve(g_entries.size());
  for (const auto& [name, e] : g_entries) {
    out.push_back({name, e->calls.load(std::memory_order_relaxed)});
  }
  std::sort(out.begin(), out.end(), [](const DivaxStubStat& a, const DivaxStubStat& b) {
    return a.calls > b.calls;
  });
  return out;
}

bool DivaxStubSetLogging(bool on) {
  return g_logging.exchange(on, std::memory_order_relaxed);
}

void DivaxStubReset() {
  // 只清零计数，不清表：已绑定的占位持有 Entry 的 shared_ptr，
  // 清表会让后续调用累加到"表外"的对象上，统计就永远为空。
  std::lock_guard<std::mutex> lk(g_mu);
  for (auto& [_, e] : g_entries) {
    e->calls.store(0, std::memory_order_relaxed);
    e->logged.store(false, std::memory_order_relaxed);
  }
}

}  // namespace divaft
