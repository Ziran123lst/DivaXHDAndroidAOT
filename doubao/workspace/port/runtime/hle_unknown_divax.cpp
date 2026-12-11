// divax-port — 语义未知的导入（42 个）
//
// 这 42 个 NID 在 eboot 的导入表里存在，但：
//   - shadPS4 的 4,304 条 NID 字典里查不到；
//   - 参考工程 divaft-aot 的契约里也没有名字；
//   - 无法从调用点反推（没有可用的调用图分析）。
//
// 处理方式：**绑定到记录型占位**，返回 0 并统计调用次数。这不是"实现"，而是
// 让它们在运行时可被观测：如果游戏真的调用它们，日志与统计会暴露出来，
// 后续可以按调用栈定位语义。相比不绑定（运行时静默走默认 stub），这样做
// 至少能在首跑时看到"到底用了哪些未知导入"。
//
// 报告里这 42 个必须单列为"未知"，不能算进"已实现"。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_unknown_divax.h"

#include "divaft/hle_stub.h"

#include <string>

namespace divaft {
namespace {

struct UnknownEntry {
  const char* nid;
  const char* lib;
};

// 42 个无语义导入，按库分组（顺序与 contract_divax.tsv 一致）。
const UnknownEntry kUnknown[] = {
    {"1HXxo-+1qCw", "libSceAudio3d"},
    {"WZpxnSAM-ds", "libSceCamera"},
    {"BWY-qKM5hxE", "libSceHmd"},
    {"s-J66ar9g50", "libSceHmd"},
    {"IWybWbR-xvA", "libSceHmd"},
    {"z-RMILqP6tE", "libSceHmd"},
    {"mKa8scOc4-k", "libSceHmd"},
    {"Ik-KpLTlf7Q", "libSceHttp"},
    {"-4GCfYdNF1s", "libSceIme"},
    {"cAnT0Rw-IwU", "libSceMouse"},
    {"x8qnXqh-tiM", "libSceMouse"},
    {"j1ITE-EoJmE", "libSceMove"},
    {"K7RlrTkI-mw", "libSceNet"},
    {"cTGkc6-TBlI", "libSceNet"},
    {"p-o74CnoNzY", "libSceNpManager"},
    {"GFhVUpRmbHE", "libSceNpManager"},
    {"bMG3cVmUmuk", "libSceNpManager"},
    {"-SUR+UoLS6c", "libSceNpTus"},
    {"v6EZ-YWRdMs", "libScePlayGo"},
    {"-RJWNMK3fC8", "libScePlayGo"},
    {"-Q1-u1a7p0g", "libScePlayGo"},
    {"MPe0EeBGM-E", "libScePlayGo"},
    {"-6srIGbLTIU", "libScePngDec"},
    {"M1TvFst-jrM", "libSceRtc"},
    {"85zul--eGXs", "libSceSaveData"},
    {"0K1yQ6Lv-Yc", "libSceSsl"},
    {"-GvBqz54ssU", "libSceUsbStorage"},
    {"+Ib-MHNUf80", "libSceUsbStorage"},
    {"K-jXhbt2gn4", "libScePosix"},
    {"wtkt-teR1so", "libScePosix"},
    {"OxhIB8LB-PQ", "libScePosix"},
    {"kBwCPsYX-m4", "libkernel"},
    {"-Wreprtu0Qs", "libkernel"},
    {"El+cQ20DynU", "libkernel"},
    {"eXbUSpEaTsA", "libkernel"},
    {"DzES9hQF4f4", "libkernel"},
    {"4+h9EzwKF4I", "libkernel"},
    {"smWEktiyyG0", "libkernel"},
    {"F8bUHwAG284", "libkernel"},
    {"g+PZd2hiacg", "libkernel"},
    {"kDh-NfxgMtE", "libkernel"},
    {"oib76F-12fk", "libkernel"},
};

}  // namespace

size_t RegisterUnknownDivaxHle(HleWire& wire) {
  size_t n = 0;
  for (const auto& e : kUnknown) {
    const std::string label = std::string("unknown:") + e.lib + ":" + e.nid;
    wire.Register(e.nid, e.lib, "(unknown)", RecordedStub(label.c_str(), 0));
    ++n;
  }
  return n;
}

size_t DivaxUnknownCount() {
  return sizeof(kUnknown) / sizeof(kUnknown[0]);
}

}  // namespace divaft
