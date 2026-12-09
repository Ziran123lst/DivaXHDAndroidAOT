// divax-port — DIVA X 加载器（原创实现）
// 解析 PS4 SELF/ELF（eboot.bin），构建 guest 内存映像，解析导入/导出/重定位。
// 实现基于对 CUSA02908 eboot 的实测；移植自参考工程，去掉了对 shadPS4/FEX 的依赖。
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace divaft {

// PS4 SELF 魔数与内容类型
constexpr uint32_t kSelfMagic = 0x1D3D154F;
constexpr uint8_t kPtNpdrmExec = 0x4;  // 零售加密（拒绝）

// ELF 程序头类型（PS4 扩展）
constexpr uint32_t kPtLoad = 1;
constexpr uint32_t kPtDynamic = 2;
constexpr uint32_t kPtSceRelro = 0x61000010;
constexpr uint32_t kPtSceDynlibdata = 0x61000000;
constexpr uint32_t kPtSceProcparam = 0x61000001;

// SCE 动态标签
constexpr uint64_t kDtSceNeededModule = 0x6100000F;
constexpr uint64_t kDtSceImportLib = 0x61000015;
constexpr uint64_t kDtSceJmprel = 0x61000029;
constexpr uint64_t kDtScePltrelsz = 0x6100002D;
constexpr uint64_t kDtSceRela = 0x6100002F;
constexpr uint64_t kDtSceRelasz = 0x61000031;
constexpr uint64_t kDtSceStrtab = 0x61000035;
constexpr uint64_t kDtSceStrsz = 0x61000037;
constexpr uint64_t kDtSceSymtab = 0x61000039;
constexpr uint64_t kDtSceSymtabsz = 0x6100003F;
constexpr uint64_t kDtInit = 0x0C;
constexpr uint64_t kDtInitArray = 0x19;
constexpr uint64_t kDtInitArraySz = 0x1B;
constexpr uint64_t kDtPreInitArray = 0x20;
constexpr uint64_t kDtPreInitArraySz = 0x21;

struct Segment {
  uint32_t type, flags;
  uint64_t offset, vaddr, filesz, memsz;
};

struct ImportSymbol {
  std::string nid, lib_code, mod_code;
  uint64_t reloc_target;  // 重定位写入的 guest 地址（GOT 槽，相对映像基址）
  uint64_t addend = 0;    // RELA addend；PS4 的 JUMP_SLOT/GLOB_DAT 通常为 0
};

// ApplyRelativeRelocations 的结果统计。
struct RelocApplyStats {
  size_t applied = 0;        // 成功写入的 RELATIVE 重定位数
  size_t out_of_bounds = 0;  // target 越界、被跳过的数量
};

struct ExportSymbol {
  std::string nid;
  uint64_t addr;  // 相对映像基址
};

struct RelativeReloc {
  uint64_t target, addend;  // 映射时写 base + addend 到 target
};

struct SelfSegInfo {
  uint32_t phdr_id;
  uint64_t file_offset;
};

struct LoadResult {
  bool ok = false;
  std::string error;
  uint64_t entry = 0;
  uint64_t image_size = 0;
  std::vector<uint8_t> image;
  std::vector<Segment> segments;
  std::vector<std::string> needed_modules;
  std::vector<ImportSymbol> imports;
  std::vector<ExportSymbol> exports;
  std::vector<RelativeReloc> relative_relocs;
  std::vector<uint64_t> preinit_funcs, init_funcs;
  uint64_t proc_param_vaddr = 0;
  size_t reloc_count = 0;
};

class DivaxLoader {
 public:
  // 从文件加载 eboot（SELF 或 ELF）。guest_base 为映像映射基址。
  // 注意：Load 只「解析」重定位到 result.relative_relocs / imports，不写入 image。
  // 需要在选定最终加载基址后调用 ApplyRelativeRelocations 完成重定位。
  LoadResult Load(const std::string& path, uint64_t guest_base = 0x10000);

  // 把 RELATIVE 重定位应用到映像：image[target] = guest_base + addend（小端 8 字节）。
  // target 是相对映像基址的偏移；越界目标跳过并计入 out_of_bounds。可重复调用（幂等）。
  static RelocApplyStats ApplyRelativeRelocations(LoadResult* image, uint64_t guest_base);

  // 是否是可加载的已解密 SELF/ELF（拒绝零售加密）。
  static bool IsLoadable(const std::vector<uint8_t>& data, std::string* reason);

 private:
  bool UnwrapSelf(const std::vector<uint8_t>& data, size_t* elf_offset, std::string* err);
  bool ParseElf(const std::vector<uint8_t>& data, size_t elf_offset, uint64_t guest_base,
                LoadResult* out, std::string* err,
                const std::vector<SelfSegInfo>* self_segs = nullptr);
  bool Relocate(const std::vector<uint8_t>& file_data, size_t elf_offset,
                const std::vector<uint8_t>& dynlibdata, LoadResult* out, std::string* err);
};

}  // namespace divaft
