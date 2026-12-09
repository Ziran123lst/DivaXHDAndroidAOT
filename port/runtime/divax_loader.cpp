// divax-port — DIVA X 加载器实现
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_loader.h"

#include <cstring>
#include <fstream>
#include <iterator>
#include <unordered_map>

namespace divaft {
namespace {

template <typename T>
T ReadLE(const uint8_t* p) {
  T v;
  std::memcpy(&v, p, sizeof(T));
  return v;  // x86-64 与 ARM64 均小端
}

template <typename T>
void WriteLE(uint8_t* p, T v) {
  std::memcpy(p, &v, sizeof(T));
}

std::string CStr(const uint8_t* base, size_t off, size_t limit) {
  size_t end = off;
  while (end < limit && base[end] != 0) ++end;
  return std::string(reinterpret_cast<const char*>(base + off), end - off);
}

}  // namespace

bool DivaxLoader::IsLoadable(const std::vector<uint8_t>& data, std::string* reason) {
  if (data.size() < 64) {
    if (reason) *reason = "file too small";
    return false;
  }
  if (ReadLE<uint32_t>(data.data()) == 0x464C457F) return true;  // 裸 ELF
  if (ReadLE<uint32_t>(data.data()) != kSelfMagic) {
    if (reason) *reason = "not SELF/ELF";
    return false;
  }
  const uint8_t content_type = data[8];
  if (content_type == kPtNpdrmExec || content_type == 0x5) {
    if (reason) *reason = "retail encrypted SELF (need decrypted dump)";
    return false;
  }
  // 校验每段未加密未压缩（已解密 dump 的 blocked 段标志位）
  const uint16_t entry_count = ReadLE<uint16_t>(data.data() + 24);
  for (int i = 0; i < entry_count; ++i) {
    const size_t off = 0x20 + static_cast<size_t>(i) * 32;
    if (off + 32 > data.size()) break;
    const uint64_t props = ReadLE<uint64_t>(data.data() + off);
    if ((props >> 1) & 1) {
      if (reason) *reason = "encrypted segment";
      return false;
    }
    if ((props >> 3) & 1) {
      if (reason) *reason = "compressed segment";
      return false;
    }
  }
  return true;
}

RelocApplyStats DivaxLoader::ApplyRelativeRelocations(LoadResult* image, uint64_t guest_base) {
  RelocApplyStats stats;
  if (!image) return stats;
  for (const auto& r : image->relative_relocs) {
    // target 是相对映像基址的偏移，写入点必须完整落在 8 字节映像内。
    if (r.target > image->image.size() || image->image.size() - r.target < sizeof(uint64_t)) {
      ++stats.out_of_bounds;
      continue;
    }
    WriteLE<uint64_t>(image->image.data() + r.target, guest_base + r.addend);
    ++stats.applied;
  }
  return stats;
}

bool DivaxLoader::UnwrapSelf(const std::vector<uint8_t>& data, size_t* elf_offset,
                             std::string* err) {
  if (ReadLE<uint32_t>(data.data()) == 0x464C457F) {
    *elf_offset = 0;
    return true;
  }
  // 内嵌 ELF 头紧随 SELF 头+条目表；按 16 字节对齐扫描定位。
  for (size_t off = 0x20; off + 4 <= data.size(); off += 16) {
    if (ReadLE<uint32_t>(data.data() + off) == 0x464C457F) {
      *elf_offset = off;
      return true;
    }
  }
  *err = "embedded ELF not found";
  return false;
}

bool DivaxLoader::ParseElf(const std::vector<uint8_t>& data, size_t elf_offset,
                           uint64_t /*guest_base*/, LoadResult* out, std::string* err,
                           const std::vector<SelfSegInfo>* self_segs) {
  const uint8_t* e = data.data() + elf_offset;
  const size_t remain = data.size() - elf_offset;
  if (remain < 64 || e[4] != 2) {
    *err = "not ELF64";
    return false;
  }

  out->entry = ReadLE<uint64_t>(e + 24);
  const uint64_t phoff = ReadLE<uint64_t>(e + 32);
  const uint16_t phentsize = ReadLE<uint16_t>(e + 54);
  const uint16_t phnum = ReadLE<uint16_t>(e + 56);

  std::vector<uint64_t> orig_off, orig_sz;  // ELF 相对偏移（SELF 段重映射参照）
  for (int i = 0; i < phnum; ++i) {
    const size_t off = phoff + static_cast<size_t>(i) * phentsize;
    if (off + 56 > remain) break;
    Segment s{};
    s.type = ReadLE<uint32_t>(e + off);
    s.flags = ReadLE<uint32_t>(e + off + 4);
    s.offset = ReadLE<uint64_t>(e + off + 8);
    s.vaddr = ReadLE<uint64_t>(e + off + 16);
    s.filesz = ReadLE<uint64_t>(e + off + 32);
    s.memsz = ReadLE<uint64_t>(e + off + 40);
    out->segments.push_back(s);
    orig_off.push_back(s.offset);
    orig_sz.push_back(s.filesz);
    if (s.type == kPtSceProcparam) out->proc_param_vaddr = s.vaddr;
  }

  // SELF：把每段 ELF 相对偏移重映射为 SELF 文件绝对偏移。
  if (self_segs) {
    for (auto& s : out->segments) {
      for (const auto& ss : *self_segs) {
        if (ss.phdr_id >= orig_off.size()) continue;
        const uint64_t po = orig_off[ss.phdr_id], ps = orig_sz[ss.phdr_id];
        if (s.offset >= po && s.offset < po + ps) {
          s.offset = ss.file_offset + (s.offset - po);
          break;
        }
      }
    }
  }

  // 构建映像：PT_LOAD + PT_SCE_RELRO
  uint64_t max_va = 0;
  for (const auto& s : out->segments) {
    if ((s.type == kPtLoad || s.type == kPtSceRelro) && s.vaddr + s.memsz > max_va)
      max_va = s.vaddr + s.memsz;
  }
  out->image_size = max_va;
  out->image.assign(static_cast<size_t>(max_va), 0);
  for (const auto& s : out->segments) {
    if (s.type != kPtLoad && s.type != kPtSceRelro) continue;
    if (s.offset + s.filesz > data.size() || s.vaddr + s.filesz > max_va) {
      *err = "segment out of bounds";
      return false;
    }
    std::memcpy(out->image.data() + s.vaddr, data.data() + s.offset,
                static_cast<size_t>(s.filesz));
  }
  return true;
}

bool DivaxLoader::Relocate(const std::vector<uint8_t>& file_data, size_t /*elf_offset*/,
                           const std::vector<uint8_t>& blob, LoadResult* out, std::string* err) {
  const Segment* dyn = nullptr;
  const Segment* dl = nullptr;
  for (const auto& s : out->segments) {
    if (s.type == kPtDynamic) dyn = &s;
    if (s.type == kPtSceDynlibdata) dl = &s;
  }
  if (!dyn || !dl) {
    *err = "missing dynamic/dynlibdata";
    return false;
  }

  // 动态段直接从文件数据读（PT_DYNAMIC 未必被 PT_LOAD 覆盖进 image）。
  const uint8_t* dyn_base = file_data.data() + dyn->offset;
  std::unordered_map<uint64_t, std::vector<uint64_t>> tags;
  for (size_t off = 0; off + 16 <= dyn->filesz; off += 16) {
    const uint64_t tag = ReadLE<uint64_t>(dyn_base + off);
    const uint64_t val = ReadLE<uint64_t>(dyn_base + off + 8);
    if (tag == 0) break;
    tags[tag].push_back(val);
  }
  auto get = [&](uint64_t t) -> uint64_t { return tags.count(t) ? tags[t][0] : 0; };

  const uint64_t strtab = get(kDtSceStrtab), strsz = get(kDtSceStrsz);
  const uint64_t symtab = get(kDtSceSymtab), symsz = get(kDtSceSymtabsz);
  if (strtab + strsz > blob.size() || symtab + symsz > blob.size()) {
    *err = "strtab/symtab out of bounds";
    return false;
  }
  auto sym_name = [&](uint32_t no) { return CStr(blob.data(), strtab + no, strtab + strsz); };

  // 依赖模块
  for (uint64_t v : tags[kDtSceNeededModule]) {
    out->needed_modules.push_back(
        CStr(blob.data(), strtab + static_cast<uint32_t>(v), strtab + strsz));
  }

  // 符号表（含 st_value）
  struct Sym {
    std::string name;
    uint16_t shndx;
    uint64_t value;
  };
  std::vector<Sym> syms;
  for (size_t off = symtab; off + 24 <= symtab + symsz; off += 24) {
    const uint32_t no = ReadLE<uint32_t>(blob.data() + off);
    const uint16_t shndx = ReadLE<uint16_t>(blob.data() + off + 6);
    const uint64_t value = ReadLE<uint64_t>(blob.data() + off + 8);
    syms.push_back({sym_name(no), shndx, value});
  }

  // 导出表：shndx != 0 且名字是 11 字符 NID 的符号。
  for (const auto& s : syms) {
    if (s.shndx == 0 || s.name.empty()) continue;
    const size_t h1 = s.name.find('#');
    const std::string nid = (h1 == std::string::npos) ? s.name : s.name.substr(0, h1);
    if (nid.size() != 11) continue;
    out->exports.push_back({nid, s.value});
  }

  // 重定位
  auto do_relocs = [&](uint64_t toff, uint64_t tsz) {
    for (size_t off = toff; off + 24 <= toff + tsz; off += 24) {
      const uint64_t target = ReadLE<uint64_t>(blob.data() + off);
      const uint64_t info = ReadLE<uint64_t>(blob.data() + off + 8);
      const uint32_t kind = static_cast<uint32_t>(info & 0xFFFFFFFF);
      const uint32_t si = static_cast<uint32_t>(info >> 32);
      out->reloc_count++;
      if (kind == 8) {  // RELATIVE
        out->relative_relocs.push_back({target, ReadLE<uint64_t>(blob.data() + off + 16)});
        continue;
      }
      if ((kind == 1 || kind == 6 || kind == 7) && si < syms.size() && syms[si].shndx == 0) {
        ImportSymbol im;
        const std::string& n = syms[si].name;
        const size_t h1 = n.find('#'), h2 = n.find('#', h1 + 1);
        im.nid = n.substr(0, h1);
        if (h1 != std::string::npos) im.lib_code = n.substr(h1 + 1, h2 - h1 - 1);
        if (h2 != std::string::npos) im.mod_code = n.substr(h2 + 1);
        im.reloc_target = target;
        im.addend = ReadLE<uint64_t>(blob.data() + off + 16);
        out->imports.push_back(im);
      }
    }
  };
  if (tags.count(kDtSceJmprel)) do_relocs(get(kDtSceJmprel), get(kDtScePltrelsz));
  if (tags.count(kDtSceRela)) do_relocs(get(kDtSceRela), get(kDtSceRelasz));

  // 模块初始化函数数组
  auto read_fn_array = [&](uint64_t arr_tag, uint64_t sz_tag, std::vector<uint64_t>* dst) {
    if (!tags.count(arr_tag)) return;
    const uint64_t arr = get(arr_tag), sz = tags.count(sz_tag) ? get(sz_tag) : 0;
    for (uint64_t off = 0; off + 8 <= sz; off += 8) {
      if (arr + off + 8 > out->image.size()) break;
      const uint64_t fn = ReadLE<uint64_t>(out->image.data() + arr + off);
      if (fn) dst->push_back(fn);
    }
  };
  read_fn_array(kDtPreInitArray, kDtPreInitArraySz, &out->preinit_funcs);
  read_fn_array(kDtInitArray, kDtInitArraySz, &out->init_funcs);
  if (tags.count(kDtInit) && get(kDtInit)) out->init_funcs.push_back(get(kDtInit));
  return true;
}

LoadResult DivaxLoader::Load(const std::string& path, uint64_t guest_base) {
  LoadResult res;
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    res.error = "cannot open " + path;
    return res;
  }
  const std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)),
                                  std::istreambuf_iterator<char>());

  std::string reason;
  if (!IsLoadable(data, &reason)) {
    res.error = reason;
    return res;
  }

  size_t elf_offset = 0;
  if (!UnwrapSelf(data, &elf_offset, &res.error)) return res;

  // SELF 段表：blocked 段 GetId=(flags>>20)&0xFFF → phdr 索引，file_offset 为 SELF 绝对偏移。
  std::vector<SelfSegInfo> self_segs;
  const bool is_self = (elf_offset != 0);
  if (is_self) {
    const uint16_t entry_count = ReadLE<uint16_t>(data.data() + 24);
    for (int i = 0; i < entry_count; ++i) {
      const size_t off = 0x20 + static_cast<size_t>(i) * 32;
      if (off + 32 > data.size()) break;
      const uint64_t flags = ReadLE<uint64_t>(data.data() + off);
      const uint64_t foff = ReadLE<uint64_t>(data.data() + off + 8);
      if ((flags & 0x800) == 0) continue;  // 仅 blocked 段承载数据
      const uint32_t id = static_cast<uint32_t>((flags >> 20) & 0xFFF);
      self_segs.push_back({id, foff});
    }
  }
  if (!ParseElf(data, elf_offset, guest_base, &res, &res.error,
                is_self ? &self_segs : nullptr))
    return res;

  // dynlibdata blob → 重定位/导入/导出
  for (const auto& s : res.segments) {
    if (s.type != kPtSceDynlibdata) continue;
    if (s.offset + s.filesz > data.size()) {
      res.error = "dynlibdata out of bounds";
      return res;
    }
    const std::vector<uint8_t> blob(data.data() + s.offset,
                                    data.data() + s.offset + s.filesz);
    if (!Relocate(data, elf_offset, blob, &res, &res.error)) return res;
    break;
  }
  res.ok = true;
  return res;
}

}  // namespace divaft
