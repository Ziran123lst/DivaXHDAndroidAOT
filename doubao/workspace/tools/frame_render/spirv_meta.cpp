// divaft — 极简 SPIR-V 元信息解析实现。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "spirv_meta.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace divaft {
namespace {

// SPIR-V 操作码（只列出用到的）
enum : uint16_t {
  kOpEntryPoint = 15,
  kOpTypeImage = 25,
  kOpTypeSampler = 26,
  kOpTypeSampledImage = 27,
  kOpTypeStruct = 30,
  kOpTypePointer = 32,
  kOpVariable = 59,
  kOpName = 5,
  kOpDecorate = 71,
  kOpMemberDecorate = 72,
};

// 装饰
enum : uint32_t {
  kDecBuiltIn = 11,
  kDecLocation = 30,
  kDecBinding = 33,
  kDecDescriptorSet = 34,
};

// 存储类
enum : uint32_t {
  kScUniformConstant = 0,
  kScInput = 1,
  kScUniform = 2,
  kScOutput = 3,
  kScPushConstant = 9,
  kScStorageBuffer = 12,
};

struct TypeInfo {
  bool is_image = false;
  bool is_sampler = false;
  bool is_sampled_image = false;
  bool is_struct = false;
  uint32_t pointee = 0;   // OpTypePointer
  uint32_t storage = 0;   // OpTypePointer 的存储类
  uint32_t sampled_image_of = 0;
};

struct VarInfo {
  uint32_t type_id = 0;
  uint32_t storage = 0;
  uint32_t binding = UINT32_MAX;
  uint32_t set = 0;
  bool has_builtin = false;
  uint32_t location = UINT32_MAX;
};

}  // namespace

const char* DescKindName(DescKind k) {
  switch (k) {
    case DescKind::SampledImage: return "sampled-image";
    case DescKind::Sampler: return "sampler";
    case DescKind::CombinedImageSampler: return "combined-image-sampler";
    case DescKind::StorageBuffer: return "storage-buffer";
    default: return "other";
  }
}

SpirvMeta ParseSpirv(const uint32_t* w, size_t n) {
  SpirvMeta m;
  if (n < 5 || w[0] != 0x07230203u) {
    m.error = "bad magic";
    return m;
  }

  std::map<uint32_t, std::string> names;
  std::map<uint32_t, TypeInfo> types;
  std::map<uint32_t, VarInfo> vars;
  // 装饰指令出现在 OpVariable 之前，必须先收集、后应用
  struct PendingDeco {
    uint32_t binding = UINT32_MAX;
    uint32_t set = 0;
    uint32_t location = UINT32_MAX;
    bool has_builtin = false;
  };
  std::map<uint32_t, PendingDeco> decos;
  std::vector<uint32_t> push_constant_type;
  std::vector<std::pair<uint32_t, uint32_t>> struct_members;  // (struct id, member count)
  uint32_t max_location_in = 0, max_location_out = 0;

  size_t i = 5;
  while (i < n) {
    const uint32_t inst = w[i];
    const uint16_t op = static_cast<uint16_t>(inst & 0xFFFFu);
    const uint16_t wc = static_cast<uint16_t>(inst >> 16);
    if (wc == 0 || i + wc > n) {
      m.error = "truncated instruction";
      return m;
    }
    const uint32_t* a = w + i + 1;
    const size_t argc = wc - 1;

    switch (op) {
      case kOpName: {
        if (argc < 2) break;
        const char* s = reinterpret_cast<const char*>(&a[1]);
        names[a[0]] = std::string(s);
        break;
      }
      case kOpEntryPoint: {
        if (argc >= 1) m.execution_model = a[0];
        break;
      }
      case kOpTypePointer: {
        if (argc >= 3) {
          TypeInfo t;
          t.pointee = a[2];
          t.storage = a[1];
          types[a[0]] = t;
        }
        break;
      }
      case kOpTypeImage: {
        if (argc >= 1) {
          TypeInfo t;
          t.is_image = true;
          types[a[0]] = t;
        }
        break;
      }
      case kOpTypeSampler: {
        if (argc >= 1) {
          TypeInfo t;
          t.is_sampler = true;
          types[a[0]] = t;
        }
        break;
      }
      case kOpTypeSampledImage: {
        if (argc >= 2) {
          TypeInfo t;
          t.is_sampled_image = true;
          t.sampled_image_of = a[1];
          types[a[0]] = t;
        }
        break;
      }
      case kOpTypeStruct: {
        if (argc >= 1) {
          TypeInfo t;
          t.is_struct = true;
          types[a[0]] = t;
          struct_members.emplace_back(a[0], static_cast<uint32_t>(argc - 1));
        }
        break;
      }
      case kOpVariable: {
        if (argc >= 3) {
          VarInfo v;
          v.type_id = a[0];
          v.storage = a[2];
          vars[a[1]] = v;
        }
        break;
      }
      case kOpDecorate: {
        if (argc < 2) break;
        PendingDeco& d = decos[a[0]];
        if (a[1] == kDecBinding && argc >= 3) d.binding = a[2];
        else if (a[1] == kDecDescriptorSet && argc >= 3) d.set = a[2];
        else if (a[1] == kDecLocation && argc >= 3) d.location = a[2];
        else if (a[1] == kDecBuiltIn) d.has_builtin = true;
        break;
      }
      case kOpMemberDecorate: {
        // OpMemberDecorate %struct member decoration ... —— 只用于推断 push constant 大小
        if (argc >= 4 && a[2] == 35 /*Decoration::Offset*/) {
          // 记录最大 offset，稍后加上成员大小粗略估计；精确大小靠 block 内最大 offset+16
          if (a[3] + 16 > m.push_constant_bytes) m.push_constant_bytes = a[3] + 16;
        }
        break;
      }
      default:
        break;
    }
    i += wc;
  }

  // 应用装饰
  for (auto& kv : vars) {
    auto dit = decos.find(kv.first);
    if (dit == decos.end()) continue;
    if (dit->second.binding != UINT32_MAX) kv.second.binding = dit->second.binding;
    if (dit->second.location != UINT32_MAX) kv.second.location = dit->second.location;
    kv.second.set = dit->second.set;
    kv.second.has_builtin = dit->second.has_builtin;
  }

  // 归类描述符与接口
  for (auto& kv : vars) {
    const uint32_t id = kv.first;
    VarInfo& v = kv.second;
    auto tit = types.find(v.type_id);
    if (tit == types.end()) continue;
    const TypeInfo& pt = tit->second;
    const TypeInfo* pointee = nullptr;
    auto pit = types.find(pt.pointee);
    if (pit != types.end()) pointee = &pit->second;

    if (v.storage == kScPushConstant) {
      // 由 OpMemberDecorate Offset 推断（上面已累计）
      continue;
    }
    if (v.storage == kScUniformConstant || v.storage == kScUniform ||
        v.storage == kScStorageBuffer) {
      DescBinding b;
      b.set = v.set;
      b.binding = (v.binding == UINT32_MAX) ? 0 : v.binding;
      auto nit = names.find(id);
      b.name = (nit != names.end()) ? nit->second : std::string();
      if (pointee) {
        if (pointee->is_sampled_image) b.kind = DescKind::CombinedImageSampler;
        else if (pointee->is_image) b.kind = DescKind::SampledImage;
        else if (pointee->is_sampler) b.kind = DescKind::Sampler;
        else if (pointee->is_struct) b.kind = DescKind::StorageBuffer;
        else b.kind = DescKind::Other;
      }
      m.descriptors.push_back(b);
    } else if (v.storage == kScInput) {
      if (!v.has_builtin) {
        ++m.num_inputs;
        if (v.location != UINT32_MAX) {
          m.input_locations.insert(v.location);
          if (v.location + 1 > max_location_in) max_location_in = v.location + 1;
        }
      }
    } else if (v.storage == kScOutput) {
      if (!v.has_builtin) {
        ++m.num_outputs;
        if (v.location != UINT32_MAX) {
          m.output_locations.insert(v.location);
          if (v.location + 1 > max_location_out) max_location_out = v.location + 1;
        }
      }
    }
  }

  (void)max_location_in;
  (void)max_location_out;
  (void)push_constant_type;
  (void)struct_members;
  m.ok = true;
  return m;
}

SpirvMeta ParseSpirvFile(const char* path) {
  SpirvMeta m;
  FILE* f = std::fopen(path, "rb");
  if (!f) {
    m.error = std::string("open failed: ") + path;
    return m;
  }
  std::fseek(f, 0, SEEK_END);
  const long len = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (len <= 0 || (len % 4) != 0) {
    std::fclose(f);
    m.error = "size not multiple of 4";
    return m;
  }
  std::vector<uint32_t> words(static_cast<size_t>(len) / 4);
  if (std::fread(words.data(), 1, static_cast<size_t>(len), f) != static_cast<size_t>(len)) {
    std::fclose(f);
    m.error = "read failed";
    return m;
  }
  std::fclose(f);
  return ParseSpirv(words.data(), words.size());
}

}  // namespace divaft
