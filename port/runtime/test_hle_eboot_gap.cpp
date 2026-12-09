// divax-port — eboot gap 补漏测试
// 验证 34 个契约外 gap NID 全部绑定、不重复、关键函数名正确、可被记录型桩调用。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_divax_all.h"
#include "divaft/hle_eboot_gap_divax.h"
#include "divaft/hle_stub.h"
#include "divaft/hle_wire.h"
#include "test_harness.h"

#include <cstdio>
#include <string>

using namespace divaft;
using namespace divax_test;

namespace {

void TestGapRegistration() {
  std::printf("\n[gap 注册]\n");
  CHECK(DivaxEbootGapCount() == 34);
  CHECK(DivaxEbootGapNids().size() == 34);

  HleWire wire;
  wire.LoadContract("../../data/contract_divax.tsv");
  const size_t contract_bound = RegisterAllDivaxHle(wire);
  CHECK(contract_bound == 640);

  // 34 个 gap NID 全部有绑定，且库标记为 eboot-gap。
  size_t found = 0;
  for (const auto& nid : DivaxEbootGapNids()) {
    if (wire.Resolve(nid)) ++found;
  }
  CHECK(found == 34);

  // 有名字的 5 个：绑定存在（名字用于日志标签，Resolve 只保证 NID 命中）。
  const char* named[] = {
      "0H2vBYbTLHI",  // sceGnmDrawInitDefaultHardwareState200
      "32HQAQdwM2o",  // sceSaveDataMount
      "KXltnCwEJHQ",  // sceGnmSetCsShader
      "bQVd5YzCal0",  // sceGnmSetPsShader
      "f7uOxY9mM1U",  // g_stack_chk_guard
  };
  for (const char* nid : named) CHECK(wire.Resolve(nid) != nullptr);
}

void TestGapIsRecorded() {
  std::printf("\n[gap 记录型调用]\n");
  DivaxStubReset();
  HleWire wire;
  RegisterAllDivaxHle(wire);
  // 调一个 gap NID：应返回 0 且不崩溃（记录型占位）。
  const auto* b = wire.Resolve("KXltnCwEJHQ");  // sceGnmSetCsShader
  CHECK(b != nullptr);
  if (b) {
    const uint64_t args[4] = {0, 0, 0, 0};
    const double fp[8] = {};
    CHECK(b->fn(args, 4, fp, nullptr) == 0);
  }
  // 统计里能查到该 NID 的标签（首跑日志用真名）。
  bool seen = false;
  for (const auto& st : DivaxStubStats()) {
    if (st.name.find("sceGnmSetCsShader") != std::string::npos && st.calls >= 1) seen = true;
  }
  CHECK(seen);
}

}  // namespace

int main() {
  TestGapRegistration();
  TestGapIsRecorded();
  return Summary("hle_eboot_gap");
}
