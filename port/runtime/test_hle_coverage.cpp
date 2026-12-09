// 覆盖率闸门：契约里每个非 bundled 的 NID 都必须有绑定。
//
// 用法：./test_hle_coverage ../../data/contract_divax.tsv
// 输出：按库列出未绑定项，最后给出总计。全部绑定时退出码 0。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_divax_all.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failed = 0;

void Check(bool cond, const std::string& what) {
  ++g_checks;
  std::printf("  %s: %s\n", cond ? "ok" : "FAIL", what.c_str());
  if (!cond) ++g_failed;
}

struct Entry {
  std::string nid, lib, name, source;
};

std::vector<Entry> LoadContract(const char* path) {
  std::vector<Entry> out;
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::vector<std::string> f;
    std::string cur;
    std::stringstream ss(line);
    while (std::getline(ss, cur, '\t')) f.push_back(cur);
    while (f.size() < 4) f.emplace_back();
    out.push_back({f[0], f[1], f[2], f[3]});
  }
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  const char* contract = argc > 1 ? argv[1] : "../../data/contract_divax.tsv";
  auto entries = LoadContract(contract);
  std::printf("[契约] %s：%zu 条\n", contract, entries.size());

  divaft::HleWire wire;
  if (!wire.LoadContract(contract)) {
    std::printf("  加载契约失败\n");
    return 2;
  }
  const size_t n = divaft::RegisterAllDivaxHle(wire);
  std::printf("[注册] 统一入口返回 %zu，HleWire 绑定 %zu\n", n, wire.registered());

  // 按库统计未绑定项
  std::map<std::string, std::vector<Entry>> missing;
  std::set<std::string> bound;
  size_t bundled = 0, unknown_lib = 0;
  for (const auto& e : entries) {
    if (wire.Resolve(e.nid)) {
      bound.insert(e.nid);
      continue;
    }
    if (e.source == "bundled") {
      ++bundled;
      continue;
    }
    if (e.lib.empty()) ++unknown_lib;
    missing[e.lib].push_back(e);
  }

  std::printf("\n[未绑定] 按库列出（bundled %zu 条不计，空库名 %zu 条）\n", bundled, unknown_lib);
  size_t total_missing = 0;
  for (auto& [lib, list] : missing) {
    std::printf("  %-26s %3zu\n", lib.empty() ? "(无库名)" : lib.c_str(), list.size());
    for (const auto& e : list) {
      std::printf("      %-14s %s\n", e.nid.c_str(), e.name.empty() ? "(无名)" : e.name.c_str());
    }
    total_missing += list.size();
  }

  const size_t need = entries.size() - bundled;
  std::printf("\n[汇总] 契约 %zu ｜ bundled %zu ｜ 需绑定 %zu ｜ 已绑定 %zu ｜ 缺口 %zu\n",
              entries.size(), bundled, need, bound.size(), total_missing);

  Check(total_missing == 0, "契约内全部非 bundled NID 已绑定");
  Check(wire.registered() == n, "统一入口返回值与绑定数一致（无覆盖丢失）");
  std::printf("\n结果: %s（%d 项断言）\n", g_failed ? "FAIL" : "ALL PASS", g_checks);
  return g_failed ? 1 : 0;
}
