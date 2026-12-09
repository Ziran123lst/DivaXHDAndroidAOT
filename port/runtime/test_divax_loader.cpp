// divax-port — 加载器测试：真实 CUSA02908 eboot + 合成 SELF/ELF 边界。
// 游戏数据存在时验证实测数字；缺失时用同格式合成样本覆盖解析分支，保证套件可独立运行。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/divax_loader.h"
#include "test_harness.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace divaft;
using namespace divax_test;

namespace {

std::vector<uint8_t> ReadFile(const char* path) {
  std::FILE* f = std::fopen(path, "rb");
  if (!f) return {};
  std::fseek(f, 0, SEEK_END);
  const long n = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (n <= 0) {
    std::fclose(f);
    return {};
  }
  std::vector<uint8_t> d(static_cast<size_t>(n));
  const bool ok = std::fread(d.data(), 1, d.size(), f) == d.size();
  std::fclose(f);
  return ok ? d : std::vector<uint8_t>{};
}

template <typename T>
void Put(std::vector<uint8_t>& d, size_t off, T v) {
  std::memcpy(d.data() + off, &v, sizeof(T));
}

// 合成一个最小裸 ELF64（1 个 PT_LOAD 段），用于无游戏数据时的分支覆盖。
std::vector<uint8_t> MakeElf() {
  std::vector<uint8_t> d(0x1000, 0);
  d[0] = 0x7F; d[1] = 'E'; d[2] = 'L'; d[3] = 'F';
  d[4] = 2;  // ELF64
  Put<uint64_t>(d, 24, 0x1000);  // entry
  Put<uint64_t>(d, 32, 64);      // phoff
  Put<uint16_t>(d, 54, 56);      // phentsize
  Put<uint16_t>(d, 56, 1);       // phnum
  // PT_LOAD: offset=0x200 vaddr=0x1000 filesz=0x100 memsz=0x100
  Put<uint32_t>(d, 64, kPtLoad);
  Put<uint64_t>(d, 64 + 8, 0x200);
  Put<uint64_t>(d, 64 + 16, 0x1000);
  Put<uint64_t>(d, 64 + 32, 0x100);
  Put<uint64_t>(d, 64 + 40, 0x100);
  d[0x200] = 0xAB;  // 段内容
  return d;
}

void TestIsLoadable() {
  std::printf("\n[可加载性判定]\n");
  std::string reason;
  CHECK(!DivaxLoader::IsLoadable({}, &reason));
  CHECK(!DivaxLoader::IsLoadable(std::vector<uint8_t>(64, 0), &reason));
  CHECK(reason == "not SELF/ELF");
  CHECK(DivaxLoader::IsLoadable(MakeElf(), &reason));
  // 零售加密 SELF：魔数 + content_type=4
  auto enc = MakeElf();
  Put<uint32_t>(enc, 0, kSelfMagic);
  enc[8] = kPtNpdrmExec;
  CHECK(!DivaxLoader::IsLoadable(enc, &reason));
  CHECK(reason.find("retail encrypted") != std::string::npos);
}

void TestSyntheticElf() {
  std::printf("\n[合成 ELF 解析]\n");
  const auto elf = MakeElf();
  DivaxLoader loader;
  // 直接经公开 Load 无法喂内存，这里用文件落地到临时路径。
  const char* path = "/tmp/divax_loader_test.elf";
  std::FILE* f = std::fopen(path, "wb");
  CHECK(f != nullptr);
  if (f) {
    std::fwrite(elf.data(), 1, elf.size(), f);
    std::fclose(f);
    const auto r = loader.Load(path);
    CHECK(r.ok);
    CHECK(r.entry == 0x1000);
    CHECK(r.image_size == 0x1100);
    CHECK(r.image.size() == 0x1100);
    CHECK(r.image[0x1000] == 0xAB);
    CHECK(r.segments.size() == 1);
  }
}

void TestRealEboot(const char* path) {
  const auto data = ReadFile(path);
  if (data.empty()) {
    std::printf("\n[真实 eboot] 跳过（未提供 %s）\n", path);
    return;
  }
  std::printf("\n[真实 eboot %s]\n", path);
  const bool base = std::strstr(path, "/base/") != nullptr;
  DivaxLoader loader;
  const auto r = loader.Load(path);
  CHECK(r.ok);
  if (!r.ok) {
    std::printf("  error: %s\n", r.error.c_str());
    return;
  }
  // 参考工程对 CUSA02908 的实测值：base 7.8MB/781 导入/38190 重定位，
  // patch 9.6MB/1025 导入/41652 重定位。允许小幅版本差异，用区间断言。
  if (base) {
    CHECK(r.image_size > 7u << 20 && r.image_size < 9u << 20);
    CHECK(r.imports.size() >= 700 && r.imports.size() <= 900);
    CHECK(r.relative_relocs.size() >= 35000 && r.relative_relocs.size() <= 42000);
  } else {
    CHECK(r.image_size > 9u << 20 && r.image_size < 11u << 20);
    CHECK(r.imports.size() >= 950 && r.imports.size() <= 1150);
    CHECK(r.relative_relocs.size() >= 38000 && r.relative_relocs.size() <= 45000);
  }
  CHECK(r.entry != 0);
  CHECK(r.proc_param_vaddr != 0);        // PT_SCE_PROCPARAM 存在
  CHECK(!r.needed_modules.empty());
  CHECK(!r.imports.empty());
  CHECK(r.reloc_count >= r.relative_relocs.size());

  // 所有导入 NID 都是 11 字符 base64 变体；重定位目标 8 字节对齐。
  bool nid_ok = true, target_ok = true;
  for (const auto& im : r.imports) {
    if (im.nid.size() != 11) nid_ok = false;
    if (im.reloc_target & 7) target_ok = false;
  }
  CHECK(nid_ok);
  CHECK(target_ok);

  // 图片前若干段应非全零（PT_LOAD 内容确实写入）。
  bool nonzero = false;
  for (size_t i = 0; i < r.image.size() && i < 0x10000; ++i) {
    if (r.image[i]) { nonzero = true; break; }
  }
  CHECK(nonzero);

  // 关键的 Gnm submit NID 应出现在导入表（契约里也有）。
  bool has_gnm = false;
  for (const auto& im : r.imports) {
    if (im.nid == "zwY0YV91TTI") { has_gnm = true; break; }
  }
  CHECK(has_gnm);

  // ── 重定位应用：image[target] 必须被写成 guest_base + addend ────────────
  auto img = loader.Load(path, 0x12340000);  // 用一个非默认基址才能测出差异
  CHECK(img.ok);
  constexpr uint64_t kBase = 0x12340000;
  const auto st = DivaxLoader::ApplyRelativeRelocations(&img, kBase);
  CHECK(st.applied == img.relative_relocs.size());
  CHECK(st.out_of_bounds == 0);
  bool all_written = true;
  for (const auto& rel : img.relative_relocs) {
    uint64_t v = 0;
    std::memcpy(&v, img.image.data() + rel.target, sizeof(v));
    if (v != kBase + rel.addend) { all_written = false; break; }
  }
  CHECK(all_written);
  // 幂等：重复应用结果不变。
  DivaxLoader::ApplyRelativeRelocations(&img, kBase);
  uint64_t first = 0, second = 0;
  const auto& r0 = img.relative_relocs[0];
  std::memcpy(&first, img.image.data() + r0.target, sizeof(first));
  DivaxLoader::ApplyRelativeRelocations(&img, kBase);
  std::memcpy(&second, img.image.data() + r0.target, sizeof(second));
  CHECK(first == second && first == kBase + r0.addend);
}

// 覆盖 ApplyRelativeRelocations 的边界：越界 target 跳过并计数。
void TestRelocBounds() {
  std::printf("\n[重定位应用边界]\n");
  LoadResult img;
  img.image.assign(0x40, 0);
  img.relative_relocs.push_back({0x20, 0x100});   // 合法
  img.relative_relocs.push_back({0x3c, 0x200});   // target+8 越界（0x3c+8 > 0x40）
  img.relative_relocs.push_back({0x100, 0x300});  // target 越界
  const auto st = DivaxLoader::ApplyRelativeRelocations(&img, 0x9000);
  CHECK(st.applied == 1);
  CHECK(st.out_of_bounds == 2);
  uint64_t v = 0;
  std::memcpy(&v, img.image.data() + 0x20, sizeof(v));
  CHECK(v == 0x9000 + 0x100);
}

}  // namespace

int main(int argc, char** argv) {
  TestIsLoadable();
  TestSyntheticElf();
  TestRelocBounds();
  // 测试循环统一传契约路径；这里只接受看起来像 eboot 的参数，否则用默认探测。
  const char* eboot = "/workspace/ext/base/CUSA02908/eboot.bin";
  if (argc > 1 && std::strstr(argv[1], "eboot") != nullptr) eboot = argv[1];
  TestRealEboot(eboot);
  return Summary("divax_loader");
}
