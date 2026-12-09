// audit_unbound.cpp — 审计真实 eboot 中「导入了但 HLE 未绑定」的 NID
//
// 用 DivaxLoader 解析 eboot，用 DivaxBootstrap（从导入表构造）装配 HLE，
// 然后遍历导入表：StubAddress(nid)==0 表示 wire 里没有实现、bootstrap 未为其分配桩，
// 即真正未绑定的 NID。输出 TSV：nid \t lib_code \t mod_code \t contract_name。
//
// 编译：见 tools/audit_unbound.sh；链接 port/runtime/build/libdivaxhle.a。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_bootstrap.h"
#include "divaft/divax_loader.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

using namespace divaft;

int main(int argc, char** argv) {
  const char* eboot = argc > 1 ? argv[1] : "/workspace/ext/base/CUSA02908/eboot.bin";
  const char* contract = argc > 2 ? argv[2] : "../../data/contract_divax.tsv";

  DivaxLoader loader;
  const LoadResult image = loader.Load(eboot);
  if (!image.ok) {
    std::fprintf(stderr, "load failed: %s\n", image.error.c_str());
    return 1;
  }

  // nullptr backend → bootstrap 内部用 NullBackend 兜底。
  DivaxBootstrap boot(nullptr, contract, image);

  // 去重后的导入 NID（按 import_symbol 聚合 lib_code/mod_code）。
  struct Info {
    std::string lib_code, mod_code, name;
    size_t got_slots = 0;
  };
  std::vector<std::string> order;
  std::set<std::string> seen;
  std::vector<Info> infos;

  auto findInfo = [&](const std::string& nid) -> Info* {
    for (auto& i : infos) if (i.name == nid) return &i; // name 域暂存 nid
    return nullptr;
  };

  for (const auto& im : image.imports) {
    Info* info = findInfo(im.nid);
    if (!info) {
      infos.push_back(Info{im.lib_code, im.mod_code, im.nid, 0});
      info = &infos.back();
      order.push_back(im.nid);
    }
    ++info->got_slots;
  }

  std::printf("# nid\tlibcode\tmodcode\tcontract_name\tgot_slots\n");
  size_t unbound = 0;
  for (const auto& nid : order) {
    const uint64_t stub = boot.trap().StubAddress(nid);
    if (stub != 0) continue;  // 已绑定（契约内 606 或 gap 34）
    ++unbound;
    Info* info = findInfo(nid);
    const std::string cname = boot.wire().ContractName(nid);
    std::printf("%s\t%s\t%s\t%s\t%zu\n", nid.c_str(), info->lib_code.c_str(),
                info->mod_code.c_str(), cname.c_str(), info->got_slots);
  }

  std::fprintf(stderr,
               "# eboot=%s imports=%zu unique_nid=%zu bound=%zu unbound=%zu\n",
               eboot, image.imports.size(), order.size(), order.size() - unbound, unbound);
  return 0;
}
