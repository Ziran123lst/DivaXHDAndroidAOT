// divax-port — 运行时装配层实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_bootstrap.h"

#include "divaft/hle_divax_all.h"

#include <fstream>
#include <sstream>

namespace divaft {
namespace {

// 从契约 TSV 读全部 NID（跳过 # 注释与空行）。HleWire 不暴露契约枚举，故在此自取。
std::vector<std::string> ReadContractNids(const std::string& path) {
  std::vector<std::string> nids;
  std::ifstream in(path);
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    const auto tab = line.find('\t');
    if (tab == std::string::npos || tab == 0) continue;
    nids.push_back(line.substr(0, tab));
  }
  return nids;
}

}  // namespace

DivaxBootstrap::DivaxBootstrap(DivaxVideoBackend* backend, const std::string& contract_path,
                               uint64_t trap_base, DivaxPm4RecordingBackend::Mapper pm4_mapper)
    : effective_backend_(backend ? backend : &null_backend_), trap_(wire_) {
  // 1) 契约元数据（NID → 名称/库），供未绑定项命名与桩表反查。
  wire_.LoadContract(contract_path);
  stats_.contract_entries = wire_.contract_size();

  // 2) 全部 HLE 绑定，图形路径用 PM4 录制后端包住。
  const auto reg = RegisterAllDivaxHleEx(wire_, nullptr, effective_backend_, true,
                                          std::move(pm4_mapper));
  stats_.hle_bindings = reg.bindings;
  recorder_ = reg.recorder;

  // 3) 为契约里所有已绑定 NID 分配宿主桩；未绑定的导入也分配（Dispatch 时按 unbound 处理）。
  import_nids_ = ReadContractNids(contract_path);
  trap_.SetBase(trap_base);
  trap_.AllocateAll(import_nids_);
  stats_.trap_stubs = trap_.size();
}

}  // namespace divaft
