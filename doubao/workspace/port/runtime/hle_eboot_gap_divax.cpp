// divax-port — eboot gap NID 补漏实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_eboot_gap_divax.h"

#include "divaft/hle_stub.h"

#include <string>

namespace divaft {
namespace {

struct GapEntry {
  const char* nid;
  const char* name;
  const char* libcode;
};

// 34 个契约外 NID（与 data/eboot_gap.tsv 一一对应）。
const GapEntry kGap[] = {
    {"-Bl9-SZ2noc", "(unknown)", "o"},
    {"-L+-8F0+gBc", "(unknown)", "o"},
    {"0H2vBYbTLHI", "sceGnmDrawInitDefaultHardwareState200", "E"},
    {"0hlfW1O4Aa4", "(unknown)", "o"},
    {"32HQAQdwM2o", "sceSaveDataMount", "Y"},
    {"4MgRw-bVNQU", "(unknown)", "E"},
    {"7dlAxeH-htg", "(unknown)", "o"},
    {"BKidCxmLC5w", "(unknown)", "o"},
    {"Bq8m04PN1zw", "(unknown)", "o"},
    {"Ecwid6wJMhY", "(unknown)", "o"},
    {"FQ9NFbBHb5Y", "(unknown)", "o"},
    {"H8AprKeZtNg", "(unknown)", "o"},
    {"KXltnCwEJHQ", "sceGnmSetCsShader", "E"},
    {"LTov9gMEqCU", "(unknown)", "o"},
    {"NLwJ3q+64bY", "(unknown)", "o"},
    {"P330P3dFF68", "(unknown)", "o"},
    {"PDX01ziUz+4", "(unknown)", "o"},
    {"QlcJbyd6jxM", "(unknown)", "o"},
    {"Qoo175Ig+-k", "(unknown)", "o"},
    {"QxqK-IdpumU", "(unknown)", "o"},
    {"RbzWN8X21hY", "(unknown)", "o"},
    {"Uw3OTZFPNt4", "(unknown)", "o"},
    {"YDnLaav6W6Q", "(unknown)", "o"},
    {"aX8H2+BBlWE", "(unknown)", "o"},
    {"bQVd5YzCal0", "sceGnmSetPsShader", "E"},
    {"f7uOxY9mM1U", "g_stack_chk_guard", "n"},
    {"kn0yiYeExgA", "(unknown)", "o"},
    {"kxXCvcat1cM", "(unknown)", "o"},
    {"mOnfZ5aNDQE", "(unknown)", "o"},
    {"pSpDCDyxkaY", "(unknown)", "o"},
    {"sqWytnhYdEg", "(unknown)", "o"},
    {"wiR+rIcbnlc", "(unknown)", "o"},
    {"yLE5H3058Ao", "(unknown)", "o"},
    {"zS94yyJRSUs", "(unknown)", "o"},
};

}  // namespace

size_t RegisterEbootGapDivaxHle(HleWire& wire) {
  size_t n = 0;
  for (const auto& e : kGap) {
    // 已有同名绑定则跳过，避免破坏契约内实现（当前 gap 均为契约外，不会命中）。
    if (wire.Resolve(e.nid)) continue;
    const std::string label = std::string("eboot-gap:") + e.name + ":" + e.nid;
    wire.Register(e.nid, "eboot-gap", e.name, RecordedStub(label.c_str(), 0));
    ++n;
  }
  return n;
}

size_t DivaxEbootGapCount() { return sizeof(kGap) / sizeof(kGap[0]); }

const std::vector<std::string>& DivaxEbootGapNids() {
  static const std::vector<std::string> kNids = [] {
    std::vector<std::string> v;
    v.reserve(DivaxEbootGapCount());
    for (const auto& e : kGap) v.emplace_back(e.nid);
    return v;
  }();
  return kNids;
}

}  // namespace divaft
