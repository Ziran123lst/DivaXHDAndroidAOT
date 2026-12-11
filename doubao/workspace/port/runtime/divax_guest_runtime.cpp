// divax-port — guest 映像运行时骨架实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_guest_runtime.h"

#include "divaft/divax_guest_call.h"
#include "divaft/divax_loader.h"

#include <algorithm>
#include <cstring>

namespace divaft {

// ── 1. guest 地址空间 ────────────────────────────────────────────────────────
bool DivaxGuestMemory::Map(uint64_t base, std::vector<uint8_t>* bytes) {
  if (!base || !bytes || bytes->empty()) return false;
  regions_.push_back({base, bytes});
  return true;
}

void DivaxGuestMemory::Clear() { regions_.clear(); }

const DivaxGuestMemory::Region* DivaxGuestMemory::Find(uint64_t addr, size_t n) const {
  for (const auto& r : regions_) {
    if (!r.bytes || r.bytes->empty()) continue;
    const uint64_t end = r.base + r.bytes->size();
    if (addr >= r.base && addr <= end && n <= end - addr) return &r;
  }
  return nullptr;
}

bool DivaxGuestMemory::Contains(uint64_t addr, size_t n) const {
  return Find(addr, n) != nullptr;
}

bool DivaxGuestMemory::Read(uint64_t addr, void* dst, size_t n) const {
  const Region* r = Find(addr, n);
  if (!r) return false;
  if (n) std::memcpy(dst, r->bytes->data() + (addr - r->base), n);
  return true;
}

bool DivaxGuestMemory::Write(uint64_t addr, const void* src, size_t n) {
  const Region* r = Find(addr, n);
  if (!r) return false;
  if (n) std::memcpy(r->bytes->data() + (addr - r->base), src, n);
  return true;
}

// ── 2. CPU 上下文互转 ────────────────────────────────────────────────────────
DivaxRegs DivaxCpuState::ToRegs() const {
  DivaxRegs out{};
  std::memcpy(out.gpr, gpr, sizeof(gpr));
  std::memcpy(out.xmm, xmm, sizeof(xmm));
  out.rip = rip;
  return out;
}

void DivaxCpuState::FromRegs(const DivaxRegs& regs) {
  std::memcpy(gpr, regs.gpr, sizeof(gpr));
  std::memcpy(xmm, regs.xmm, sizeof(xmm));
  rip = regs.rip;
}

// ── 3. 最小取指/执行器 ───────────────────────────────────────────────────────
bool DivaxMiniCpu::Fetch(uint8_t* op) {
  if (!mem_.Read(state_.rip, op, 1)) {
    ++stats_.mem_faults;
    return false;
  }
  return true;
}

namespace {
constexpr DivaxStepResult StepOk(uint8_t op, const char* note) {
  return {DivaxStepStatus::kOk, 0, op, note};
}
constexpr DivaxStepResult StepFault(uint8_t op, const char* note) {
  return {DivaxStepStatus::kMemFault, 0, op, note};
}
constexpr DivaxStepResult StepDecode(uint8_t op, const char* note) {
  return {DivaxStepStatus::kDecodeError, 0, op, note};
}
}  // namespace

DivaxStepResult DivaxMiniCpu::DecodeAndExecute() {
  DivaxCpuState& s = state_;
  const uint64_t start = s.rip;
  uint64_t cur = start;

  // 指令流读取辅助：全部经 guest 内存，越界即 mem fault。
  auto rb = [&](uint8_t& v) -> bool {
    if (!mem_.Read(cur, &v, 1)) { ++stats_.mem_faults; return false; }
    ++cur;
    return true;
  };
  auto rd64 = [&](uint64_t& v) -> bool {
    if (!mem_.Read(cur, &v, 8)) { ++stats_.mem_faults; return false; }
    cur += 8;
    return true;
  };
  auto rd32 = [&](int32_t& v) -> bool {
    if (!mem_.Read(cur, &v, 4)) { ++stats_.mem_faults; return false; }
    cur += 4;
    return true;
  };
  auto rd8 = [&](int8_t& v) -> bool {
    if (!mem_.Read(cur, &v, 1)) { ++stats_.mem_faults; return false; }
    ++cur;
    return true;
  };

  uint8_t op = 0;
  if (!rb(op)) return StepFault(op, "fetch opcode");

  // REX 前缀（0x40..0x4F）。bit3=W 须置 1（我们只认 64 位操作）。
  uint8_t rex = 0;
  if ((op & 0xF0) == 0x40) {
    rex = op;
    if (!rb(op)) return StepFault(op, "fetch opcode after REX");
    if (!(rex & 0x08)) return StepDecode(op, "REX.W required");
  }
  const unsigned rex_r = (rex & 0x04) ? 8u : 0u;  // 扩展 reg
  const unsigned rex_x = (rex & 0x02) ? 8u : 0u;  // 扩展 index
  const unsigned rex_b = (rex & 0x01) ? 8u : 0u;  // 扩展 rm/base

  // 调用公共逻辑：先压返回地址，命中桩则 Dispatch，否则跳转。
  auto do_call = [&](uint64_t target, uint64_t ret_addr, const char* note) -> DivaxStepResult {
    const uint64_t sp = s.gpr[kRsp] - 8;
    if (!mem_.Write(sp, ret_addr)) { ++stats_.mem_faults; return StepFault(op, note); }
    s.gpr[kRsp] = sp;
    if (sink_ && sink_->IsTrap(target)) {
      DivaxRegs regs = s.ToRegs();
      sink_->Dispatch(target, &regs);
      s.FromRegs(regs);
      ++stats_.traps;
      return {DivaxStepStatus::kTrapTaken, target, op, note};
    }
    s.rip = target;
    return StepOk(op, note);
  };

  // ModRM 解码：输出 reg 字段、rm（寄存器下标或 guest 内存地址）。
  unsigned modrm_reg = 0, rm_index = 0;
  uint64_t rm_value = 0, rm_addr = 0;
  bool rm_is_reg = false;
  auto decode_modrm = [&]() -> bool {
    uint8_t mrm = 0;
    if (!rb(mrm)) return false;
    const unsigned mod = mrm >> 6;
    modrm_reg = ((mrm >> 3) & 7) | rex_r;
    const unsigned rm = (mrm & 7) | rex_b;
    if (mod == 3) {
      rm_is_reg = true;
      rm_index = rm;
      rm_value = s.gpr[rm];
      return true;
    }
    rm_is_reg = false;
    int64_t disp = 0;
    uint64_t base = 0;
    if ((mrm & 7) == 4) {  // SIB
      uint8_t sib = 0;
      if (!rb(sib)) return false;
      const unsigned scale = 1u << (sib >> 6);
      const unsigned index = ((sib >> 3) & 7) | rex_x;
      const unsigned sib_base = (sib & 7) | rex_b;
      if (index != 4) base += s.gpr[index] * static_cast<uint64_t>(scale);
      if (sib_base == 5 && mod == 0) {
        int32_t d = 0;
        if (!rd32(d)) return false;
        base += static_cast<int64_t>(d);
      } else {
        base += s.gpr[sib_base];
      }
    } else if ((mrm & 7) == 5 && mod == 0) {  // RIP-relative
      int32_t d = 0;
      if (!rd32(d)) return false;
      base = cur + static_cast<int64_t>(d);  // cur 已越过 disp32
    } else {
      base = s.gpr[rm];
    }
    if (mod == 1) {
      int8_t d = 0;
      if (!rd8(d)) return false;
      disp = static_cast<int64_t>(d);
    } else if (mod == 2) {
      int32_t d = 0;
      if (!rd32(d)) return false;
      disp = static_cast<int64_t>(d);
    }
    rm_addr = base + static_cast<uint64_t>(disp);
    return true;
  };

  auto read_rm = [&](uint64_t* out) -> bool {
    if (rm_is_reg) { *out = rm_value; return true; }
    return mem_.Read(rm_addr, out, 8);
  };
  auto write_rm = [&](uint64_t v) -> bool {
    if (rm_is_reg) { s.gpr[rm_index] = v; return true; }
    return mem_.Write(rm_addr, &v, 8);
  };

  switch (op) {
    case 0x90:  // NOP
      s.rip = cur;
      return StepOk(op, "nop");
    case 0xF4:  // HLT
      s.rip = cur;
      return {DivaxStepStatus::kHalted, 0, op, "hlt"};
    case 0xC3:  // RET
      {
        uint64_t target = 0;
        if (!mem_.Read(s.gpr[kRsp], &target, 8)) { ++stats_.mem_faults; return StepFault(op, "ret"); }
        s.gpr[kRsp] += 8;
        s.rip = target;
        return StepOk(op, "ret");
      }
    case 0xE8:  // CALL rel32
      {
        int32_t rel = 0;
        if (!rd32(rel)) return StepFault(op, "call rel32");
        const uint64_t ret_addr = cur;
        const uint64_t target = cur + static_cast<int64_t>(rel);
        return do_call(target, ret_addr, "call rel32");
      }
    case 0xB8: case 0xB9: case 0xBA: case 0xBB:  // MOV r64, imm64 (B8+r)
    case 0xBC: case 0xBD: case 0xBE: case 0xBF:
      {
        const unsigned reg = (op & 7) | rex_b;
        uint64_t imm = 0;
        if (!rd64(imm)) return StepFault(op, "mov imm64");
        s.gpr[reg] = imm;
        s.rip = cur;
        return StepOk(op, "mov imm64");
      }
    case 0xFF:  // CALL r/m64 (modrm.reg == 2)
      {
        if (!decode_modrm()) return StepFault(op, "call rm decode");
        if (modrm_reg != 2) return StepDecode(op, "unsupported FF group");
        uint64_t target = 0;
        if (!read_rm(&target)) { ++stats_.mem_faults; return StepFault(op, "call rm read"); }
        return do_call(target, cur, "call rm");
      }
    case 0x31:  // XOR r/m64, r64
      {
        if (!decode_modrm()) return StepFault(op, "xor decode");
        uint64_t a = 0;
        if (!read_rm(&a)) { ++stats_.mem_faults; return StepFault(op, "xor read"); }
        if (!write_rm(a ^ s.gpr[modrm_reg])) { ++stats_.mem_faults; return StepFault(op, "xor write"); }
        s.rip = cur;
        return StepOk(op, "xor");
      }
    case 0x83:  // ADD/SUB r/m64, imm8 (modrm.reg 0=add, 5=sub)
      {
        if (!decode_modrm()) return StepFault(op, "imm group decode");
        int8_t imm8 = 0;
        if (!rd8(imm8)) return StepFault(op, "imm group imm");
        uint64_t a = 0;
        if (!read_rm(&a)) { ++stats_.mem_faults; return StepFault(op, "imm group read"); }
        const uint64_t delta = static_cast<uint64_t>(static_cast<int64_t>(imm8));
        uint64_t result = a;
        if (modrm_reg == 0) result = a + delta;
        else if (modrm_reg == 5) result = a - delta;
        else return StepDecode(op, "unsupported 83 group");
        if (!write_rm(result)) { ++stats_.mem_faults; return StepFault(op, "imm group write"); }
        s.rip = cur;
        return StepOk(op, modrm_reg == 0 ? "add" : "sub");
      }
    case 0x89:  // MOV r/m64, r64
      {
        if (!decode_modrm()) return StepFault(op, "mov rm decode");
        if (!write_rm(s.gpr[modrm_reg])) { ++stats_.mem_faults; return StepFault(op, "mov rm write"); }
        s.rip = cur;
        return StepOk(op, "mov rm");
      }
    default:
      return StepDecode(op, "unsupported opcode");
  }
}

DivaxStepResult DivaxMiniCpu::Step() {
  DivaxStepResult r = DecodeAndExecute();
  if (r.status == DivaxStepStatus::kDecodeError) ++stats_.decode_errors;
  return r;
}

uint64_t DivaxMiniCpu::Run(uint64_t max_steps) {
  uint64_t done = 0;
  while (done < max_steps) {
    const DivaxStepResult r = Step();
    ++done;
    if (r.status == DivaxStepStatus::kHalted ||
        r.status == DivaxStepStatus::kDecodeError ||
        r.status == DivaxStepStatus::kMemFault) {
      break;
    }
  }
  return done;
}

// ── 4. 装配层 ────────────────────────────────────────────────────────────────
DivaxGuestRuntime::DivaxGuestRuntime(const std::string& contract_path,
                                     DivaxVideoBackend* backend, uint64_t trap_base)
    : contract_path_(contract_path),
      backend_(backend),
      trap_base_(trap_base),
      cpu_(memory_, this) {
  boot_.emplace(backend, contract_path, trap_base);
}

bool DivaxGuestRuntime::Rebuild(std::string* err) {
  memory_.Clear();
  if (!image_.ok || image_.image.empty()) {
    if (err) *err = "empty image";
    return false;
  }

  // 恒等映射：映像宿主缓冲区地址即 guest 基址；RELATIVE/导入 GOT 写入 guest 地址。
  image_base_ = reinterpret_cast<uint64_t>(image_.image.data());
  DivaxLoader::ApplyRelativeRelocations(&image_, image_base_);
  boot_->ApplyImportsToImage(&image_);
  memory_.Map(image_base_, &image_.image);

  // 栈：独立宿主缓冲区，向下增长；栈顶 16 字节对齐。
  const size_t stack_bytes = static_cast<size_t>(
      std::max<uint64_t>(kDefaultStackSize, image_.image_size / 16));
  stack_.assign(stack_bytes, 0);
  const uint64_t stack_base = reinterpret_cast<uint64_t>(stack_.data());
  memory_.Map(stack_base, &stack_);

  // 回调哨兵：1 字节 HLT，作为 host→guest 回调的伪返回地址。
  sentinel_.assign(1, 0xF4);
  sentinel_addr_ = reinterpret_cast<uint64_t>(sentinel_.data());
  memory_.Map(sentinel_addr_, &sentinel_);

  // 重新映射已加载的 bundled PRX（Rebind 后需恢复）。
  for (const auto& m : modules_) {
    if (m && m->image.ok) memory_.Map(m->base, &m->image.image);
  }

  entry_ = image_base_ + image_.entry;
  DivaxCpuState& s = cpu_.state();
  s = DivaxCpuState{};
  s.rip = entry_;
  // 栈向下增长，但 host_trap.Dispatch 读 [sp+8 .. sp+8+64] 的栈参窗口，
  // 故初始 RSP 须在缓冲区顶部留出该窗口（+ 安全余量），避免越界。
  constexpr uint64_t kStackTopReserve = 256;
  s.gpr[kRsp] = stack_base + stack_.size() - kStackTopReserve;
  loaded_ = true;
  return true;
}

bool DivaxGuestRuntime::Load(const std::string& eboot_path, std::string* err) {
  DivaxLoader loader;
  LoadResult image = loader.Load(eboot_path);
  if (!image.ok) {
    if (err) *err = image.error;
    return false;
  }
  // bootstrap 需按导入表分配桩；用「从 LoadResult 构造」的重载原地重建。
  boot_.emplace(backend_, contract_path_, image, trap_base_);
  image_ = std::move(image);
  return Rebuild(err);
}

bool DivaxGuestRuntime::Adopt(LoadResult image, std::string* err) {
  if (!image.ok) {
    if (err) *err = image.error;
    return false;
  }
  boot_.emplace(backend_, contract_path_, image, trap_base_);
  image_ = std::move(image);
  return Rebuild(err);
}

bool DivaxGuestRuntime::Rebind(std::string* err) { return Rebuild(err); }

const DivaxBundledModule* DivaxGuestRuntime::LoadModule(const std::string& prx_path,
                                                        std::string* err) {
  DivaxLoader loader;
  LoadResult image = loader.Load(prx_path);
  if (!image.ok) {
    if (err) *err = image.error;
    return nullptr;
  }

  auto mod = std::make_unique<DivaxBundledModule>();
  mod->path = prx_path;
  mod->image = std::move(image);

  // 恒等映射：PRX 映像宿主缓冲区地址即 guest 基址；应用 RELATIVE 重定位。
  mod->base = reinterpret_cast<uint64_t>(mod->image.image.data());
  DivaxLoader::ApplyRelativeRelocations(&mod->image, mod->base);

  // 构建导出表：nid → guest 地址（base + 导出偏移）。
  for (const auto& e : mod->image.exports) mod->exports[e.nid] = mod->base + e.addr;

  // 映射进 guest 地址空间。
  memory_.Map(mod->base, &mod->image.image);

  // 为 PRX 自身的导入分配 HLE 桩（若 wire 有实现），并回填其 GOT 槽。
  // 这样 PRX 调用 libkernel 等系统库时也能落到 HLE。
  for (const auto& im : mod->image.imports) {
    const uint64_t stub = boot_->trap().Allocate(im.nid);
    if (!stub) continue;
    if (im.reloc_target > mod->image.image.size() ||
        mod->image.image.size() - im.reloc_target < sizeof(uint64_t)) {
      continue;
    }
    const uint64_t value = stub + im.addend;
    std::memcpy(mod->image.image.data() + im.reloc_target, &value, sizeof(value));
    ++mod->import_wired;
  }

  const DivaxBundledModule* ret = mod.get();
  modules_.push_back(std::move(mod));
  return ret;
}

uint64_t DivaxGuestRuntime::ResolveImport(const std::string& nid) const {
  // 1) HLE 桩优先（契约内 606 + eboot gap 34）。
  const uint64_t stub = boot_->trap().StubAddress(nid);
  if (stub) return stub;
  // 2) bundled PRX 导出。
  for (const auto& m : modules_) {
    if (!m) continue;
    const auto it = m->exports.find(nid);
    if (it != m->exports.end()) return it->second;
  }
  return 0;
}

DivaxLinkStats DivaxGuestRuntime::LinkImports(LoadResult* image) const {
  DivaxLinkStats stats;
  if (!image) return stats;
  for (const auto& im : image->imports) {
    if (im.reloc_target > image->image.size() ||
        image->image.size() - im.reloc_target < sizeof(uint64_t)) {
      ++stats.out_of_bounds;
      continue;
    }
    const uint64_t target = ResolveImport(im.nid);
    if (!target) {
      ++stats.unresolved;
      continue;
    }
    const uint64_t value = target + im.addend;
    std::memcpy(image->image.data() + im.reloc_target, &value, sizeof(value));
    if (boot_->trap().StubAddress(im.nid)) ++stats.hle;
    else ++stats.bundled;
  }
  return stats;
}

size_t DivaxGuestRuntime::UnresolvedImportCount() const {
  size_t n = 0;
  for (const auto& im : image_.imports) {
    if (ResolveImport(im.nid) == 0) ++n;
  }
  return n;
}

bool DivaxGuestRuntime::IsTrap(uint64_t addr) const {
  return boot_->trap().Contains(addr);
}

uint64_t DivaxGuestRuntime::Dispatch(uint64_t addr, DivaxRegs* regs) {
  return boot_->trap().Dispatch(addr, regs);
}

namespace {
// 线程内当前活跃的运行时；guest-call 钩子据此路由回调。
thread_local DivaxGuestRuntime* g_active_runtime = nullptr;

uint64_t GuestInvokeThunk(uint64_t fn, const uint64_t* args, unsigned count) {
  DivaxGuestRuntime* rt = g_active_runtime;
  return rt ? rt->CallGuest(fn, args, count) : 0;
}
}  // namespace

void DivaxGuestRuntime::InstallGuestInvoke() {
  g_active_runtime = this;
  DivaxSetGuestInvoke(&GuestInvokeThunk);
}

void DivaxGuestRuntime::UninstallGuestInvoke() {
  DivaxSetGuestInvoke(nullptr);
  g_active_runtime = nullptr;
}

uint64_t DivaxGuestRuntime::CallGuest(uint64_t fn, const uint64_t* args, unsigned count) {
  if (!loaded_ || !fn) return 0;
  ++stats_.guest_calls;

  // 保存当前上下文（宿主可能正停在某个 HLE 桩中途）。
  const DivaxCpuState saved = cpu_.state();
  DivaxCpuState& s = cpu_.state();
  s = DivaxCpuState{};
  s.rip = fn;

  // 前 6 个整数参走寄存器（SysV），其余压栈。
  static constexpr unsigned kArgRegs[6] = {kRdi, kRsi, kRdx, kRcx, kR8, kR9};
  const unsigned reg_args = std::min<unsigned>(count, 6);
  for (unsigned i = 0; i < reg_args; ++i) s.gpr[kArgRegs[i]] = args[i];

  // 栈上布局（进入 fn 时 RSP 指向此处）：
  //   [rsp]   = 伪返回地址（哨兵 HLT）
  //   [rsp+8] = 第 7 个整数参，[rsp+16] = 第 8 个 ... （SysV 栈参顺序）
  // 栈向下增长，从保存的 RSP 往下压。
  const unsigned stack_args = count > 6 ? count - 6 : 0;
  uint64_t sp = saved.gpr[kRsp] - 8 * (1 + stack_args);
  memory_.Write(sp, sentinel_addr_);
  for (unsigned i = 0; i < stack_args; ++i) memory_.Write(sp + 8 * (i + 1), args[6 + i]);
  s.gpr[kRsp] = sp;

  cpu_.Run(100000);
  const uint64_t ret = s.gpr[kRax];
  cpu_.state() = saved;  // 恢复：回调不应扰动被中断的 guest 线程上下文
  return ret;
}

}  // namespace divaft
