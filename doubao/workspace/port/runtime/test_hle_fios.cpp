// SPDX-License-Identifier: GPL-2.0-or-later
// libSceFios2 HLE 测试：文件/目录/状态/异步 op/路径映射。
// 用宿主临时目录做后端，验证 HLE 语义与句柄管理，不需要 PS4 环境。
#include "divaft/hle_fios_divax.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace divaft;

namespace {
int failures = 0;
#define CHECK(...) do { \
    if (!(__VA_ARGS__)) { std::printf("  FAIL: %d: %s\n", __LINE__, #__VA_ARGS__); ++failures; } \
    else std::printf("  ok:   %s\n", #__VA_ARGS__); \
  } while (0)

uint64_t Neg(int e) { return static_cast<uint64_t>(static_cast<int64_t>(-e)); }
uint64_t Ptr(const void* p) { return reinterpret_cast<uint64_t>(p); }

struct TempDir {
  std::string path;
  TempDir() {
    char tmpl[] = "/tmp/divax-fios-XXXXXX";
    if (char* p = mkdtemp(tmpl)) path = p;
  }
  ~TempDir() {
    if (path.empty()) return;
    for (const char* f : {"/a.bin", "/b.bin", "/sub"}) ::remove((path + f).c_str());
    ::rmdir((path + "/sub").c_str());
    ::rmdir(path.c_str());
  }
  std::string operator+(const char* name) const { return path + name; }
};

void WriteHostFile(const std::string& path, const void* data, size_t size) {
  const int fd = ::open(path.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0644);
  if (fd < 0) return;
  ssize_t ignored = ::write(fd, data, size);
  (void)ignored;
  ::close(fd);
}

uint64_t Call(HleWire& wire, const char* nid, std::vector<uint64_t> args) {
  const HleBinding* b = wire.Resolve(nid);
  if (!b) return 0xdeadbeef;
  args.resize(14, 0);
  return b->fn(args.data(), static_cast<unsigned>(args.size()), nullptr, nullptr);
}

// 回调记录
struct CallbackLog {
  int count = 0;
  uint64_t ctx = 0;
  int32_t op = 0, error = 0;
  int64_t result = 0;
} g_cb;

void OnOpDone(uint64_t ctx, int32_t op, int32_t error, int64_t result) {
  ++g_cb.count;
  g_cb.ctx = ctx;
  g_cb.op = op;
  g_cb.error = error;
  g_cb.result = result;
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("== libSceFios2 HLE ==\n");
  HleWire wire;
  if (argc > 1 && !wire.LoadContract(argv[1])) {
    std::printf("  契约加载失败: %s\n", argv[1]);
    return 1;
  }
  const size_t registered = RegisterFiosDivaxHle(wire);
  std::printf("  注册 %zu 个 Fios2 函数\n", registered);
  CHECK(registered == 22);

  TempDir tmp;
  CHECK(!tmp.path.empty());
  DivaxFiosReset();
  DivaxFiosSetGameRoot(tmp.path.c_str());
  DivaxFiosSetCallbackInvoker(&OnOpDone);

  std::printf("\n[生命周期]\n");
  CHECK(Call(wire, "wAKZ-det+yo", {}) == 0);

  std::printf("\n[文件读写]\n");
  const std::string file_a = tmp + "/a.bin";
  WriteHostFile(file_a, "0123456789", 10);
  int32_t fh = -1;
  CHECK(Call(wire, "b44anV2D7K0", {Ptr(&fh), Ptr(file_a.c_str()), 0}) == 0);
  CHECK(fh >= 0);
  CHECK(Call(wire, "8IGjwtnvYwI", {static_cast<uint64_t>(fh)}) == 1);

  std::vector<char> buf(8, 0);
  CHECK(Call(wire, "Bn2ZF4ZjeuQ", {static_cast<uint64_t>(fh), Ptr(buf.data()), 4}) == 4);
  CHECK(std::memcmp(buf.data(), "0123", 4) == 0);
  CHECK(Call(wire, "MrRFrdgpsx8", {static_cast<uint64_t>(fh)}) == 4);
  CHECK(Call(wire, "xReSebwKApA", {static_cast<uint64_t>(fh), 6, SEEK_SET}) == 6);
  std::fill(buf.begin(), buf.end(), 0);
  CHECK(Call(wire, "Bn2ZF4ZjeuQ", {static_cast<uint64_t>(fh), Ptr(buf.data()), 8}) == 4);
  CHECK(std::memcmp(buf.data(), "6789", 4) == 0);
  CHECK(Call(wire, "Bn2ZF4ZjeuQ", {static_cast<uint64_t>(fh), Ptr(buf.data()), 8}) == 0);  // EOF
  CHECK(Call(wire, "AOujSGqU+ms", {static_cast<uint64_t>(fh)}) == 0);
  CHECK(Call(wire, "8IGjwtnvYwI", {static_cast<uint64_t>(fh)}) == 0);

  // 打不开的文件
  int32_t missing_fh = 0;
  const std::string missing = tmp + "/nope.bin";
  CHECK(Call(wire, "b44anV2D7K0", {Ptr(&missing_fh), Ptr(missing.c_str()), 0}) == Neg(ENOENT));
  CHECK(missing_fh == -1);

  std::printf("\n[错误句柄]\n");
  std::fill(buf.begin(), buf.end(), 0);
  CHECK(Call(wire, "Bn2ZF4ZjeuQ", {999, Ptr(buf.data()), 4}) == Neg(EBADF));
  CHECK(Call(wire, "MrRFrdgpsx8", {999}) == Neg(EBADF));
  CHECK(Call(wire, "xReSebwKApA", {999, 0, SEEK_SET}) == Neg(EBADF));
  CHECK(Call(wire, "AOujSGqU+ms", {999}) == Neg(EBADF));
  CHECK(Call(wire, "0-p4O8FINmU", {999}) == Neg(EBADF));
  CHECK(Call(wire, "odjOGg8harg", {999, Ptr(buf.data())}) == Neg(EBADF));
  CHECK(Call(wire, "8IGjwtnvYwI", {999}) == 0);
  // 只读句柄写入 → 负错误码
  int32_t ro = -1;
  CHECK(Call(wire, "b44anV2D7K0", {Ptr(&ro), Ptr(file_a.c_str()), 0}) == 0);
  CHECK(static_cast<int64_t>(Call(wire, "Kl-TbrDU9YM", {static_cast<uint64_t>(ro), Ptr("x"), 1})) < 0);
  CHECK(Call(wire, "AOujSGqU+ms", {static_cast<uint64_t>(ro)}) == 0);

  std::printf("\n[stat]\n");
  struct {
    int64_t size;
    uint64_t atime, mtime, ctime;
    uint32_t flags, reserved;
    int64_t uid, gid, dev, ino, mode;
  } st{};
  CHECK(Call(wire, "jayvY07C5dk", {Ptr(file_a.c_str()), Ptr(&st)}) == 0);
  CHECK(st.size == 10 && st.flags == 0 && S_ISREG(st.mode));
  CHECK(Call(wire, "jayvY07C5dk", {Ptr(tmp.path.c_str()), Ptr(&st)}) == 0);
  CHECK(st.flags == 1 && S_ISDIR(st.mode));
  CHECK(Call(wire, "jayvY07C5dk", {Ptr(missing.c_str()), Ptr(&st)}) == Neg(ENOENT));

  std::printf("\n[目录枚举]\n");
  const std::string sub = tmp + "/sub";
  CHECK(Call(wire, "nWuza0ZdfqA", {Ptr(sub.c_str())}) == 0);
  CHECK(Call(wire, "nWuza0ZdfqA", {Ptr(sub.c_str())}) == 0);  // 已存在视为成功
  WriteHostFile(tmp + "/b.bin", "xy", 2);

  int32_t dh = -1;
  CHECK(Call(wire, "GGqucL9F+YI", {Ptr(&dh), Ptr(tmp.path.c_str()), 0}) == 0);
  CHECK(dh >= 0 && Call(wire, "8IGjwtnvYwI", {static_cast<uint64_t>(dh)}) == 1);
  std::vector<uint8_t> entry(0x108, 0);
  std::vector<std::string> names;
  uint32_t dir_type = 0;
  for (int i = 0; i < 8; ++i) {
    const uint64_t r = Call(wire, "odjOGg8harg", {static_cast<uint64_t>(dh), Ptr(entry.data())});
    if (r != 0) break;
    names.emplace_back(reinterpret_cast<const char*>(entry.data()));
    if (names.back() == "sub") std::memcpy(&dir_type, entry.data() + 0x100, 4);
  }
  CHECK(names.size() == 3);  // a.bin + b.bin + sub
  const bool has_a = std::find(names.begin(), names.end(), "a.bin") != names.end();
  const bool has_b = std::find(names.begin(), names.end(), "b.bin") != names.end();
  const bool has_sub = std::find(names.begin(), names.end(), "sub") != names.end();
  CHECK(has_a && has_b && has_sub);
  CHECK(dir_type == 2);
  CHECK(Call(wire, "odjOGg8harg", {static_cast<uint64_t>(dh), Ptr(entry.data())}) ==
        static_cast<uint64_t>(static_cast<int64_t>(-1)));
  CHECK(Call(wire, "0-p4O8FINmU", {static_cast<uint64_t>(dh)}) == 0);
  CHECK(Call(wire, "GGqucL9F+YI", {Ptr(&dh), Ptr(missing.c_str()), 0}) == Neg(ENOENT));

  std::printf("\n[路径映射]\n");
  int32_t mapped = -1;
  CHECK(Call(wire, "b44anV2D7K0", {Ptr(&mapped), Ptr("/app0/a.bin"), 0}) == 0);
  CHECK(mapped >= 0 && Call(wire, "AOujSGqU+ms", {static_cast<uint64_t>(mapped)}) == 0);
  DivaxFiosMount("/psarc", tmp.path.c_str());
  CHECK(Call(wire, "b44anV2D7K0", {Ptr(&mapped), Ptr("/psarc/b.bin"), 0}) == 0);
  CHECK(mapped >= 0 && Call(wire, "AOujSGqU+ms", {static_cast<uint64_t>(mapped)}) == 0);
  CHECK(Call(wire, "b44anV2D7K0", {Ptr(&mapped), Ptr("/psarcx/b.bin"), 0}) == Neg(ENOENT));

  std::printf("\n[异步 op]\n");
  g_cb = CallbackLog{};
  int32_t adh = -1;
  struct {
    int64_t deadline;
    uint64_t callback;
    uint64_t ctx;
    uint32_t flags, tag;
    uint64_t user;
    uint64_t reserved;
  } op_attr{0, reinterpret_cast<uint64_t>(&OnOpDone), 0xabcd, 0, 0, 0, 0};
  const uint64_t op = Call(wire, "uCkgJOrYUL4", {0, Ptr(&adh), Ptr(tmp.path.c_str()), Ptr(&op_attr)});
  CHECK(static_cast<int64_t>(op) > 0 && adh >= 0);
  CHECK(g_cb.count == 1 && g_cb.op == static_cast<int32_t>(op) && g_cb.error == 0 && g_cb.ctx == 0xabcd);
  CHECK(Call(wire, "SnoQQWnGK9I", {op}) == 0);
  CHECK(Call(wire, "SnoQQWnGK9I", {999}) == Neg(EINVAL));
  CHECK(Call(wire, "+FRvKknUj1I", {op}) == 0);  // DHOpen 的实际计数为 0
  CHECK(Call(wire, "5cyEcilO-J0", {op}) == 0);
  CHECK(Call(wire, "SnoQQWnGK9I", {op}) == Neg(EINVAL));
  CHECK(Call(wire, "0-p4O8FINmU", {static_cast<uint64_t>(adh)}) == 0);

  // 失败路径也回调
  g_cb = CallbackLog{};
  const uint64_t bad_op = Call(wire, "uCkgJOrYUL4", {0, Ptr(&adh), Ptr(missing.c_str()), Ptr(&op_attr)});
  CHECK(static_cast<int64_t>(bad_op) == -ENOENT);
  CHECK(g_cb.count == 1 && g_cb.error == -ENOENT && adh == -1);

  std::printf("\n[删除与统计]\n");
  CHECK(Call(wire, "KsVTc04kN9k", {Ptr(file_a.c_str())}) == 0);
  CHECK(Call(wire, "jayvY07C5dk", {Ptr(file_a.c_str()), Ptr(&st)}) == Neg(ENOENT));
  CHECK(Call(wire, "KsVTc04kN9k", {Ptr(file_a.c_str())}) == Neg(ENOENT));
  const DivaxFiosStats stats = DivaxFiosGetStats();
  CHECK(stats.opens == 4 && stats.opens_failed == 2);
  CHECK(stats.reads == 3 && stats.dirs == 2 && stats.ops == 1 && stats.callbacks == 2);

  std::printf("\n[IOFilter]\n");
  CHECK(Call(wire, "lgITuBsRo2o", {0, 0, 0}) == 0);
  CHECK(Call(wire, "ahIXyuwF0-o", {0}) == 0);
  CHECK(Call(wire, "OIGbkgGOu6E", {}) != 0);
  CHECK(Call(wire, "3HAgPl1v+4" + 1, {}) == 0xdeadbeef);  // 未注册 NID 不误报
  CHECK(Call(wire, "3HAgZPl1v+4", {}) == 0);              // Terminate

  DivaxFiosReset();
  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
