// divax-port — libSceFios2 文件 IO HLE 实现
//
// 参数约定按官方 SDK 原型（首个参数就是 fh*/path/dh*）：
//   sceFiosFHOpenSync(fh*, path, params) / sceFiosFHCloseSync(fh) /
//   sceFiosFHReadSync(fh, buf, size) / sceFiosFHWriteSync(fh, buf, size) /
//   sceFiosFHSeek(fh, offset, whence) / sceFiosFHTell(fh) /
//   sceFiosStatSync(path, stat*) / sceFiosDeleteSync(path) / sceFiosDirectoryCreateSync(path) /
//   sceFiosDHOpen(op*, dh*, path, attr) / sceFiosDHOpenSync(dh*, path, attr) /
//   sceFiosDHReadSync(dh, dirent*) / sceFiosDHCloseSync(dh)
// 参考工程 divaft-aot 的 hle_fios.cpp 对 FHOpen/FHClose/FHRead/FHWrite/DHRead/Stat/Delete 多跳了
// 一个首参（把 a[1] 当句柄），与同一文件里 FHSeek/FHTell 的取法自相矛盾；本实现按 SDK 取参。
// 首次真机运行时用 DivaxFiosSetTrace 打印实参即可确认。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_fios_divax.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace divaft {
namespace {

std::mutex g_mu;
std::string g_root;
std::vector<std::pair<std::string, std::string>> g_mounts;  // guest 前缀 → 宿主目录
std::unordered_map<int32_t, int> g_fh;                      // guest FH → 宿主 fd
std::unordered_map<int32_t, DIR*> g_dh;                     // guest DH → 宿主 DIR*
std::unordered_map<int32_t, int64_t> g_ops;                 // op 句柄 → 实际字节数
int32_t g_next_fh = 1000, g_next_dh = 2000, g_next_op = 1;
DivaxFiosCallback g_callback = nullptr;
DivaxFiosTrace g_trace = nullptr;
DivaxFiosStats g_stats;

// SceFiosOpAttr：0x30 字节，回调在 +0x08，上下文在 +0x10。
struct FiosOpAttr {
  int64_t deadline;         // 0x00
  uint64_t callback;        // 0x08 void (*)(ctx, op, error, result)
  uint64_t callback_ctx;    // 0x10
  uint32_t priority_flags;  // 0x18
  uint32_t user_tag;        // 0x1c
  uint64_t user_ptr;        // 0x20
  uint64_t reserved;        // 0x28
};

// SceFiosStat：size, atime, mtime, ctime, flags, reserved, uid, gid, dev, ino, mode。
struct FiosStat {
  int64_t size;
  uint64_t atime, mtime, ctime;
  uint32_t flags, reserved;
  int64_t uid, gid, dev, ino, mode;
};

// SceFiosDirent：0x108 字节（name[256] + type@0x100，1=文件 2=目录）。布局待真机日志校准。
constexpr size_t kDirentSize = 0x108;
constexpr size_t kDirentNameMax = 256;
constexpr uint32_t kTypeFile = 1, kTypeDir = 2;

int64_t S64(uint64_t v) { return static_cast<int64_t>(v); }
uint64_t NegErrno(int e) { return static_cast<uint64_t>(static_cast<int64_t>(-e)); }

std::string GameRootLocked() {
  if (!g_root.empty()) return g_root;
  if (const char* e = std::getenv("DIVAX_GAME_ROOT"); e && *e) {
    g_root = e;
  } else {
    char buf[4096];
    g_root = getcwd(buf, sizeof(buf)) ? buf : ".";
  }
  return g_root;
}

std::string MapPath(const char* guest_path) {
  if (!guest_path) return {};
  std::string s(guest_path);
  if (s.empty()) return s;
  std::lock_guard<std::mutex> lock(g_mu);
  const std::string app = "/app0";
  auto under = [&s](const std::string& prefix) {
    return s.size() > prefix.size() && s.compare(0, prefix.size(), prefix) == 0 &&
           s[prefix.size()] == '/';
  };
  if (s == app) return GameRootLocked();
  if (under(app)) return GameRootLocked() + s.substr(app.size());
  for (const auto& m : g_mounts) {
    if (s == m.first) return m.second;
    if (under(m.first)) return m.second + s.substr(m.first.size());
  }
  return s;  // 相对路径按宿主 CWD，其余绝对路径直通
}

int HostFd(int32_t handle) {
  std::lock_guard<std::mutex> lock(g_mu);
  const auto it = g_fh.find(handle);
  return it == g_fh.end() ? -1 : it->second;
}

DIR* HostDir(int32_t handle) {
  std::lock_guard<std::mutex> lock(g_mu);
  const auto it = g_dh.find(handle);
  return it == g_dh.end() ? nullptr : it->second;
}

void FireCallback(uint64_t attr_ptr, int32_t op, int32_t error, int64_t result) {
  if (!attr_ptr) return;
  const auto* attr = reinterpret_cast<const FiosOpAttr*>(attr_ptr);
  if (!attr->callback) return;
  DivaxFiosCallback cb;
  {
    std::lock_guard<std::mutex> lock(g_mu);
    cb = g_callback;
    ++g_stats.callbacks;
  }
  if (cb) cb(attr->callback_ctx, op, error, result);
}

// 异步 op 内联完成：失败返回负错误码并回调错误，成功返回新 op 句柄。
int64_t CompleteOp(uint64_t attr_ptr, int64_t count, int error) {
  if (error) {
    FireCallback(attr_ptr, 0, -error, 0);
    return -error;
  }
  int32_t op;
  {
    std::lock_guard<std::mutex> lock(g_mu);
    op = g_next_op++;
    g_ops[op] = count;
    ++g_stats.ops;
  }
  FireCallback(attr_ptr, op, 0, count);
  return op;
}

void FillStat(FiosStat* out, const struct stat& st) {
  std::memset(out, 0, sizeof(*out));
  out->size = st.st_size;
  out->atime = static_cast<uint64_t>(st.st_atime);
  out->mtime = static_cast<uint64_t>(st.st_mtime);
  out->ctime = static_cast<uint64_t>(st.st_ctime);
  out->flags = S_ISDIR(st.st_mode) ? 1u : 0u;  // 目录标志（待真机日志校准）
  out->uid = st.st_uid;
  out->gid = st.st_gid;
  out->dev = st.st_dev;
  out->ino = st.st_ino;
  out->mode = st.st_mode;
}

}  // namespace

void DivaxFiosSetGameRoot(const char* host_dir) {
  std::lock_guard<std::mutex> lock(g_mu);
  g_root = host_dir ? host_dir : "";
}

void DivaxFiosMount(const char* guest_point, const char* host_dir) {
  if (!guest_point || !host_dir) return;
  std::string point(guest_point);
  while (point.size() > 1 && point.back() == '/') point.pop_back();
  std::lock_guard<std::mutex> lock(g_mu);
  g_mounts.emplace_back(point, std::string(host_dir));
}

void DivaxFiosSetCallbackInvoker(DivaxFiosCallback cb) {
  std::lock_guard<std::mutex> lock(g_mu);
  g_callback = cb;
}

void DivaxFiosSetTrace(DivaxFiosTrace trace) {
  std::lock_guard<std::mutex> lock(g_mu);
  g_trace = trace;
}

DivaxFiosStats DivaxFiosGetStats() {
  std::lock_guard<std::mutex> lock(g_mu);
  return g_stats;
}

void DivaxFiosReset() {
  std::lock_guard<std::mutex> lock(g_mu);
  for (auto& kv : g_fh) close(kv.second);
  for (auto& kv : g_dh) closedir(kv.second);
  g_fh.clear();
  g_dh.clear();
  g_ops.clear();
  g_mounts.clear();
  g_root.clear();
  g_callback = nullptr;
  g_trace = nullptr;
  g_stats = DivaxFiosStats{};
}

size_t RegisterFiosDivaxHle(HleWire& wire) {
  size_t n = 0;
  // 统一包一层 trace：真机首跑时打印实参即可确认参数约定。
  auto reg = [&](const char* nid, const char* name, HleFn fn) {
    HleFn traced = [name, fn](const uint64_t* a, unsigned count) -> uint64_t {
      const uint64_t ret = fn(a, count);
      DivaxFiosTrace trace;
      {
        std::lock_guard<std::mutex> lock(g_mu);
        trace = g_trace;
      }
      if (trace) trace(name, a, count, ret);
      return ret;
    };
    wire.Register(nid, "libSceFios2", name, std::move(traced));
    ++n;
  };

  // ── 生命周期 ──────────────────────────────────────────────────────────────
  reg("wAKZ-det+yo", "sceFiosInitialize", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  reg("3HAgZPl1v+4", "sceFiosTerminate", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto& kv : g_fh) close(kv.second);
    for (auto& kv : g_dh) closedir(kv.second);
    g_fh.clear();
    g_dh.clear();
    g_ops.clear();
    return 0;
  });

  // ── 文件句柄 ──────────────────────────────────────────────────────────────
  // sceFiosFHOpenSync(fh*, path, params) → 0 / 负错误码
  reg("b44anV2D7K0", "sceFiosFHOpenSync", [](const uint64_t* a, unsigned) -> uint64_t {
    const std::string host = MapPath(reinterpret_cast<const char*>(a[1]));
    const int fd = open(host.c_str(), O_RDONLY, 0644);
    const int err = fd < 0 ? errno : 0;
    {
      std::lock_guard<std::mutex> lock(g_mu);
      if (fd < 0) ++g_stats.opens_failed;
      else ++g_stats.opens;
    }
    if (fd < 0) {
      if (a[0]) *reinterpret_cast<int32_t*>(a[0]) = -1;
      return NegErrno(err);
    }
    int32_t handle;
    {
      std::lock_guard<std::mutex> lock(g_mu);
      handle = g_next_fh++;
      g_fh[handle] = fd;
    }
    if (a[0]) *reinterpret_cast<int32_t*>(a[0]) = handle;
    return 0;
  });

  // sceFiosFHCloseSync(fh)
  reg("AOujSGqU+ms", "sceFiosFHCloseSync", [](const uint64_t* a, unsigned) -> uint64_t {
    const int32_t handle = static_cast<int32_t>(a[0]);
    int fd;
    {
      std::lock_guard<std::mutex> lock(g_mu);
      const auto it = g_fh.find(handle);
      if (it == g_fh.end()) return NegErrno(EBADF);
      fd = it->second;
      g_fh.erase(it);
    }
    return close(fd) == 0 ? 0 : NegErrno(errno);
  });

  // sceFiosFHReadSync(fh, buf, size) → 读到的字节数 / 负错误码
  reg("Bn2ZF4ZjeuQ", "sceFiosFHReadSync", [](const uint64_t* a, unsigned) -> uint64_t {
    const int fd = HostFd(static_cast<int32_t>(a[0]));
    if (fd < 0) return NegErrno(EBADF);
    const int64_t want = S64(a[2]);
    if (want < 0) return NegErrno(EINVAL);
    const ssize_t got = read(fd, reinterpret_cast<void*>(a[1]), static_cast<size_t>(want));
    if (got < 0) return NegErrno(errno);
    std::lock_guard<std::mutex> lock(g_mu);
    ++g_stats.reads;
    return static_cast<uint64_t>(got);
  });

  // sceFiosFHWriteSync(fh, buf, size) → 写入的字节数 / 负错误码
  reg("Kl-TbrDU9YM", "sceFiosFHWriteSync", [](const uint64_t* a, unsigned) -> uint64_t {
    const int fd = HostFd(static_cast<int32_t>(a[0]));
    if (fd < 0) return NegErrno(EBADF);
    const int64_t want = S64(a[2]);
    if (want < 0) return NegErrno(EINVAL);
    const ssize_t put = write(fd, reinterpret_cast<const void*>(a[1]), static_cast<size_t>(want));
    if (put < 0) return NegErrno(errno);
    std::lock_guard<std::mutex> lock(g_mu);
    ++g_stats.writes;
    return static_cast<uint64_t>(put);
  });

  // sceFiosFHSeek(fh, offset, whence) → 新偏移 / 负错误码
  reg("xReSebwKApA", "sceFiosFHSeek", [](const uint64_t* a, unsigned) -> uint64_t {
    const int fd = HostFd(static_cast<int32_t>(a[0]));
    if (fd < 0) return NegErrno(EBADF);
    const off_t r = lseek(fd, static_cast<off_t>(S64(a[1])), static_cast<int>(a[2]));
    return r < 0 ? NegErrno(errno) : static_cast<uint64_t>(r);
  });

  // sceFiosFHTell(fh) → 当前偏移 / 负错误码
  reg("MrRFrdgpsx8", "sceFiosFHTell", [](const uint64_t* a, unsigned) -> uint64_t {
    const int fd = HostFd(static_cast<int32_t>(a[0]));
    if (fd < 0) return NegErrno(EBADF);
    const off_t r = lseek(fd, 0, SEEK_CUR);
    return r < 0 ? NegErrno(errno) : static_cast<uint64_t>(r);
  });

  // sceFiosIsValidHandle(handle) → 1/0（FH 与 DH 共用句柄空间）
  reg("8IGjwtnvYwI", "sceFiosIsValidHandle", [](const uint64_t* a, unsigned) -> uint64_t {
    const int32_t handle = static_cast<int32_t>(a[0]);
    std::lock_guard<std::mutex> lock(g_mu);
    return (g_fh.count(handle) || g_dh.count(handle)) ? 1 : 0;
  });

  // ── 路径与目录操作 ────────────────────────────────────────────────────────
  // sceFiosStatSync(path, stat*) → 0 / 负错误码
  reg("jayvY07C5dk", "sceFiosStatSync", [](const uint64_t* a, unsigned) -> uint64_t {
    const std::string host = MapPath(reinterpret_cast<const char*>(a[0]));
    struct stat st;
    if (stat(host.c_str(), &st) != 0) return NegErrno(errno);
    if (a[1]) FillStat(reinterpret_cast<FiosStat*>(a[1]), st);
    return 0;
  });

  // sceFiosDeleteSync(path)
  reg("KsVTc04kN9k", "sceFiosDeleteSync", [](const uint64_t* a, unsigned) -> uint64_t {
    const std::string host = MapPath(reinterpret_cast<const char*>(a[0]));
    return remove(host.c_str()) == 0 ? 0 : NegErrno(errno);
  });

  // sceFiosDirectoryCreateSync(path)：已存在视为成功。
  reg("nWuza0ZdfqA", "sceFiosDirectoryCreateSync", [](const uint64_t* a, unsigned) -> uint64_t {
    const std::string host = MapPath(reinterpret_cast<const char*>(a[0]));
    if (mkdir(host.c_str(), 0755) == 0 || errno == EEXIST) return 0;
    return NegErrno(errno);
  });

  // ── 目录句柄 ──────────────────────────────────────────────────────────────
  // DHOpen(op*, dh*, path, attr) / DHOpenSync(dh*, path, attr)：attr 仅异步用。
  auto dh_open = [](const char* path_ptr, uint64_t dh_out, uint64_t attr_ptr) -> uint64_t {
    const std::string host = MapPath(reinterpret_cast<const char*>(path_ptr));
    DIR* d = opendir(host.c_str());
    const bool async = attr_ptr != 0;
    if (!d) {
      const int err = errno;
      if (dh_out) *reinterpret_cast<int32_t*>(dh_out) = -1;
      return async ? static_cast<uint64_t>(CompleteOp(attr_ptr, 0, err)) : NegErrno(err);
    }
    int32_t handle;
    {
      std::lock_guard<std::mutex> lock(g_mu);
      handle = g_next_dh++;
      g_dh[handle] = d;
      ++g_stats.dirs;
    }
    if (dh_out) *reinterpret_cast<int32_t*>(dh_out) = handle;
    return async ? static_cast<uint64_t>(CompleteOp(attr_ptr, 0, 0)) : 0;
  };
  reg("GGqucL9F+YI", "sceFiosDHOpenSync", [dh_open](const uint64_t* a, unsigned) -> uint64_t {
    return dh_open(reinterpret_cast<const char*>(a[1]), a[0], 0);
  });
  reg("uCkgJOrYUL4", "sceFiosDHOpen", [dh_open](const uint64_t* a, unsigned) -> uint64_t {
    return dh_open(reinterpret_cast<const char*>(a[2]), a[1], a[3]);
  });

  // sceFiosDHReadSync(dh, dirent*) → 0 / 负错误码；枚举结束返回 -1
  reg("odjOGg8harg", "sceFiosDHReadSync", [](const uint64_t* a, unsigned) -> uint64_t {
    DIR* d = HostDir(static_cast<int32_t>(a[0]));
    if (!d) return NegErrno(EBADF);
    if (!a[1]) return NegErrno(EINVAL);
    struct dirent* e = nullptr;
    do {
      e = readdir(d);
    } while (e && (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0));
    auto* out = reinterpret_cast<uint8_t*>(a[1]);
    std::memset(out, 0, kDirentSize);
    if (!e) return static_cast<uint64_t>(static_cast<int64_t>(-1));
    std::snprintf(reinterpret_cast<char*>(out), kDirentNameMax, "%s", e->d_name);
    const uint32_t type = (e->d_type == DT_DIR) ? kTypeDir : kTypeFile;
    std::memcpy(out + kDirentNameMax, &type, sizeof(type));
    return 0;
  });

  // sceFiosDHCloseSync(dh)
  reg("0-p4O8FINmU", "sceFiosDHCloseSync", [](const uint64_t* a, unsigned) -> uint64_t {
    DIR* d;
    {
      std::lock_guard<std::mutex> lock(g_mu);
      const auto it = g_dh.find(static_cast<int32_t>(a[0]));
      if (it == g_dh.end()) return NegErrno(EBADF);
      d = it->second;
      g_dh.erase(it);
    }
    return closedir(d) == 0 ? 0 : NegErrno(errno);
  });

  // ── 异步 op（同步模型：调用即完成）────────────────────────────────────────
  reg("SnoQQWnGK9I", "sceFiosOpWait", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_ops.count(static_cast<int32_t>(a[0])) ? 0 : NegErrno(EINVAL);
  });
  reg("+FRvKknUj1I", "sceFiosOpGetActualCount", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lock(g_mu);
    const auto it = g_ops.find(static_cast<int32_t>(a[0]));
    return it == g_ops.end() ? 0 : static_cast<uint64_t>(it->second);
  });
  reg("5cyEcilO-J0", "sceFiosOpDelete", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lock(g_mu);
    g_ops.erase(static_cast<int32_t>(a[0]));
    return 0;
  });

  // ── IOFilter ──────────────────────────────────────────────────────────────
  reg("lgITuBsRo2o", "sceFiosIOFilterAdd", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  reg("ahIXyuwF0-o", "sceFiosIOFilterRemove", [](const uint64_t*, unsigned) -> uint64_t { return 0; });
  // sceFiosIOFilterPsarcDearchiver()：返回非空滤镜描述符。
  // 真 psarc 解包未实现；提取版 dump 的数据已展开在游戏根，不需要该滤镜。
  reg("OIGbkgGOu6E", "sceFiosIOFilterPsarcDearchiver", [](const uint64_t*, unsigned) -> uint64_t {
    static uint64_t descriptor = 1;
    return reinterpret_cast<uint64_t>(&descriptor);
  });

  return n;
}

std::string DivaxFiosMapPath(const std::string& guest_path) {
  return MapPath(guest_path.c_str());
}

}  // namespace divaft
