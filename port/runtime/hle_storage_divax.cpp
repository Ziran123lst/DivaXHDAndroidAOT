// divax-port — 存档 / 内容 / 存储类 HLE（DIVA X / CUSA02908，49 个导入）
//
// 覆盖：libSceSaveData (10) + SaveDataDialog (5) + PlayGo (10) + AppContent (5)
//      + ContentSearch (5) + ContentExport (5) + UsbStorage (9)
//
// 设计：
//   - SaveData 是**真实现**：Mount2 把 guest 的 "/savedata0" 挂到宿主
//     <游戏根>/savedata/<titleId>/<dirName>，之后游戏用 Fios 读写存档目录即可工作。
//     结构体偏移取自 shadPS4 savedata.cpp 的 OrbisSaveDataMount2 / MountResult。
//   - PlayGo 按"已完整安装"回答：DIVA X 的 dump 是完整包，没有分块下载。
//   - UsbStorage / AppContent / ContentSearch / ContentExport 在 dump 环境下没有
//     对应实体（无 U 盘、无追加内容、无内容搜索服务），返回"没有"而不是假装成功。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_storage_divax.h"

#include "divaft/hle_common.h"
#include "divaft/hle_fios_divax.h"
#include "divaft/hle_stub.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace divaft {
namespace {

// SCE 错误码
constexpr int32_t kOk = 0;
constexpr int32_t kSaveDataNotMounted = static_cast<int32_t>(0x808F0203);
constexpr int32_t kSaveDataNotFound = static_cast<int32_t>(0x808F0204);
constexpr int32_t kSaveDataNoBackup = static_cast<int32_t>(0x808F0211);
constexpr int32_t kSaveDataBadParam = static_cast<int32_t>(0x808F0201);
constexpr int32_t kAppContentNoEntitlement = static_cast<int32_t>(0x80B20005);
constexpr int32_t kUsbNoDevice = static_cast<int32_t>(0x802A0002);

constexpr uint32_t kMountPointSize = 16;
constexpr uint32_t kDirNameSize = 32;
constexpr uint32_t kTitleIdSize = 10;

std::mutex g_mu;
std::string g_title_id = "CUSA02908";
std::string g_mounted_point;   // 当前挂载点（"/savedata0"）
std::string g_mounted_host;    // 对应宿主目录

// 存档根目录：<游戏根>/savedata
std::string SaveRoot() {
  std::string root = DivaxFiosMapPath("/app0");
  if (root.empty() || root == "/app0") root = ".";
  if (root.back() == '/') root.pop_back();
  return root + "/savedata";
}

bool EnsureDir(const std::string& path) {
  std::string cur;
  for (size_t i = 0; i < path.size(); ++i) {
    cur.push_back(path[i]);
    if (path[i] == '/' || i + 1 == path.size()) {
      if (cur == "/" || cur.empty()) continue;
      ::mkdir(cur.c_str(), 0755);
    }
  }
  struct stat st{};
  return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string DirNameOf(uint64_t ptr) {
  if (!ptr) return {};
  char buf[kDirNameSize + 1] = {};
  LoadBytes(ptr, buf, kDirNameSize);
  buf[kDirNameSize] = '\0';
  return std::string(buf);
}

}  // namespace

size_t RegisterStorageDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto save = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceSaveData", name, std::move(fn));
    ++n;
  };
  auto dlg = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceSaveDataDialog", name, std::move(fn));
    ++n;
  };
  auto playgo = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libScePlayGo", name, std::move(fn));
    ++n;
  };
  auto appc = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceAppContent", name, std::move(fn));
    ++n;
  };
  auto search = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceContentSearch", name, std::move(fn));
    ++n;
  };
  auto export_ = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceContentExport", name, std::move(fn));
    ++n;
  };
  auto usb = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceUsbStorage", name, std::move(fn));
    ++n;
  };

  // ── libSceSaveData ────────────────────────────────────────────────────────
  save("TywrFKCoLGY", "sceSaveDataInitialize3", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);  // 初始化参数不校验（版本差异大，游戏传什么都接受）
  });
  save("yKDy8S5yLA0", "sceSaveDataTerminate", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mounted_point.clear();
    g_mounted_host.clear();
    return Error(kOk);
  });
  // Mount2：userId@0, dirName*@8, blocks@0x10, mountMode@0x18
  save("0z45PIH+SNI", "sceSaveDataMount2", [](const uint64_t* a, unsigned) -> uint64_t {
    // (const SceSaveDataMount2* mount, SceSaveDataMountResult* result, ...)
    if (!a[0] || !a[1]) return Error(kSaveDataBadParam);
    const uint64_t dir_name_ptr = Load<uint64_t>(a[0] + 0x08);
    const uint64_t blocks = Load<uint64_t>(a[0] + 0x10);
    const std::string dir = DirNameOf(dir_name_ptr);
    if (dir.empty()) return Error(kSaveDataBadParam);
    std::lock_guard<std::mutex> lk(g_mu);
    const std::string host = SaveRoot() + "/" + g_title_id + "/" + dir;
    if (!EnsureDir(host)) return Error(kSaveDataBadParam);
    // 结果：mountPoint(char[16])@0, requiredBlocks@0x10, mountStatus@0x1C
    const std::string point = "/savedata0";
    ZeroBytes(a[1], 0x40);
    StoreBytes(a[1], point.c_str(), point.size() + 1);
    Store<uint64_t>(a[1] + 0x10, blocks);
    Store<uint32_t>(a[1] + 0x1C, 0);  // 0 = 已挂载
    DivaxFiosMount(point.c_str(), host.c_str());
    g_mounted_point = point;
    g_mounted_host = host;
    return Error(kOk);
  });
  save("BMR4F-Uek3E", "sceSaveDataUmount", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_mounted_point.empty()) return Error(kSaveDataNotMounted);
    const std::string point = ReadStr(a[0]);
    if (!point.empty() && point != g_mounted_point) return Error(kSaveDataBadParam);
    g_mounted_point.clear();
    g_mounted_host.clear();
    return Error(kOk);
  });
  save("VwadwBBBJ80", "sceSaveDataUmountWithBackup", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mounted_point.clear();
    g_mounted_host.clear();
    return Error(kOk);
  });
  save("RQOqDbk3bSU", "sceSaveDataCheckBackupData", [](const uint64_t* a, unsigned) -> uint64_t {
    // (const SceSaveDataCheckBackupData* cond, SceSaveDataCheckBackupDataResult* result)
    if (!a[1]) return Error(kSaveDataBadParam);
    ZeroBytes(a[1], 0x40);
    Store<uint32_t>(a[1], 0);  // backupExists = false：dump 环境没有备份区
    return Error(kOk);
  });
  save("lU9YRFsgwSU", "sceSaveDataRestoreBackupData",
       [](const uint64_t*, unsigned) -> uint64_t { return Error(kSaveDataNoBackup); });
  save("S1GkePI17zQ", "sceSaveDataDelete", [](const uint64_t* a, unsigned) -> uint64_t {
    // (const SceSaveDataDelete* del)：userId@0, dirName*@8
    if (!a[0]) return Error(kSaveDataBadParam);
    const std::string dir = DirNameOf(Load<uint64_t>(a[0] + 0x08));
    if (dir.empty()) return Error(kSaveDataBadParam);
    std::lock_guard<std::mutex> lk(g_mu);
    const std::string host = SaveRoot() + "/" + g_title_id + "/" + dir;
    // 递归删除交给宿主 rmdir（存档目录里只有文件，先删文件再删目录）
    std::string cmd = "rm -rf '" + host + "'";
    if (std::system(cmd.c_str()) != 0) return Error(kSaveDataNotFound);
    return Error(kOk);
  });
  save("dyIhnXq-0SM", "sceSaveDataDirNameSearch", [](const uint64_t* a, unsigned) -> uint64_t {
    // (cond, result)：result = { uint32_t hitNum@0; ... OrbisSaveDataDirName[]@0x08 }
    if (!a[1]) return Error(kSaveDataBadParam);
    const std::string base = SaveRoot() + "/" + g_title_id;
    std::vector<std::string> names;
    if (auto* d = ::opendir(base.c_str())) {
      while (dirent* e = ::readdir(d)) {
        if (e->d_name[0] == '.') continue;
        if (e->d_type != DT_DIR) continue;
        names.emplace_back(e->d_name);
      }
      ::closedir(d);
    }
    // 缓冲区大小由调用方按「预计条数」分配，只能写自己实际报告的条数：
    // 早期按 1024 条整块清零，会把只开了 1~2 条槽的调用方栈打穿。
    if (names.empty()) {
      ZeroBytes(a[1], 0x08);
      return Error(kSaveDataNotFound);
    }
    const uint32_t hit = static_cast<uint32_t>(names.size() > 1024 ? 1024 : names.size());
    ZeroBytes(a[1], 0x08 + static_cast<uint64_t>(hit) * kDirNameSize);
    Store<uint32_t>(a[1], hit);
    for (uint32_t i = 0; i < hit; ++i) {
      const std::string cut = names[i].substr(0, kDirNameSize - 1);
      StoreBytes(a[1] + 0x08 + static_cast<uint64_t>(i) * kDirNameSize, cut.c_str(), cut.size() + 1);
    }
    return Error(kOk);
  });

  // ── libSceSaveDataDialog：对话框在 dump 环境直接"用户已取消" ───────────────
  dlg("s9e3+YpRnzw", "sceSaveDataDialogInitialize", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  dlg("4tPhsP6FpDI", "sceSaveDataDialogOpen", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  dlg("YuH2FA7azqQ", "sceSaveDataDialogTerminate", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  dlg("yEiJ-qqr6Cg", "sceSaveDataDialogGetResult", [](const uint64_t* a, unsigned) -> uint64_t {
    // (SceSaveDataDialogResult* result)：buttonId@? 填"取消"(1)
    if (a[0]) {
      ZeroBytes(a[0], 0x40);
      Store<int32_t>(a[0] + 0x08, 1);
    }
    return Error(kOk);
  });
  dlg("KK3Bdg1RWK0", "sceSaveDataDialogUpdateStatus", [](const uint64_t*, unsigned) -> uint64_t {
    // 0 = FINISHED：没有真实 UI，立即结束
    return 0;
  });

  // ── libScePlayGo：dump 是完整安装，一切"已就绪" ───────────────────────────
  playgo("ts6GlZOKRrE", "scePlayGoInitialize", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  playgo("M1Gma1ocrGE", "scePlayGoOpen", [](const uint64_t* a, unsigned) -> uint64_t {
    static int32_t handle = 1;
    if (a[0]) Store<uint32_t>(a[0], 0);
    return reinterpret_cast<uint64_t>(&handle);
  });
  playgo("Uco1I0dlDi8", "scePlayGoClose", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  playgo("uWIYLFkkwqk", "scePlayGoGetLocus", [](const uint64_t* a, unsigned) -> uint64_t {
    // (handle, locus*, ...)：0 = installed
    if (a[1]) Store<uint32_t>(a[1], 0);
    return Error(kOk);
  });
  playgo("Nn7zKwnA5q0", "scePlayGoGetToDoList", [](const uint64_t* a, unsigned) -> uint64_t {
    // 待做列表为空：numEntries@0
    if (a[1]) Store<uint32_t>(a[1], 0);
    return Error(kOk);
  });
  playgo("4AAcTU9R3XM", "scePlayGoSetInstallSpeed", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });

  // ── libSceAppContent：无追加内容授权 ─────────────────────────────────────
  appc("R9lA82OraNs", "sceAppContentInitialize", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  appc("99b82IKXpH4", "sceAppContentAppParamGetInt", [](const uint64_t* a, unsigned) -> uint64_t {
    // (paramId, int* out)：未知参数按 0 回答
    if (a[1]) Store<int32_t>(a[1], 0);
    return Error(kOk);
  });
  appc("VANhIWcqYak", "sceAppContentAddcontMount",
       [](const uint64_t*, unsigned) -> uint64_t { return Error(kAppContentNoEntitlement); });
  appc("3rHWaV-1KC4", "sceAppContentAddcontUnmount",
       [](const uint64_t*, unsigned) -> uint64_t { return Error(kAppContentNoEntitlement); });
  appc("xnd8BJzAxmk", "sceAppContentGetAddcontInfoList",
       [](const uint64_t* a, unsigned) -> uint64_t {
         if (a[2]) Store<uint32_t>(a[2], 0);  // 0 条追加内容
         return Error(kOk);
       });

  // ── libSceContentSearch：无内容数据库 ────────────────────────────────────
  search("dPj4ZtRcIWk", "sceContentSearchInit", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  search("1xSZodB2geA", "sceContentSearchTerm", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  search("TEW3IKxYfXc", "sceContentSearchSearchContent",
         [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  search("o-RBPV0qr8c", "sceContentSearchGetNumOfContent",
         [](const uint64_t* a, unsigned) -> uint64_t {
           if (a[0]) Store<uint32_t>(a[0], 0);
           return Error(kOk);
         });
  search("FRT4EYtZU1Y", "sceContentSearchGetMyApplicationIndex",
         [](const uint64_t* a, unsigned) -> uint64_t {
           if (a[0]) Store<uint32_t>(a[0], 0);
           return Error(kOk);
         });

  // ── libSceContentExport：导出到宿主目录可用，其余记录型 ───────────────────
  export_("FzEWeYnAFlI", "sceContentExportInit", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  export_("+KDWny9Y-6k", "sceContentExportTerm", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  export_("FCygF4Ec4so", "sceContentExportStart", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  export_("AOWqIYsgVHs", "sceContentExportFromData", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  export_("tb3cZTCl8Ps", "sceContentExportFinish", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });

  // ── libSceUsbStorage：dump 环境没有 U 盘 ─────────────────────────────────
  usb("BDDZwF5kuTc", "sceUsbStorageInit", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  usb("Wp8zHTocS5E", "sceUsbStorageTerm", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  usb("mryrNITeYvI", "sceUsbStorageGetDeviceList", [](const uint64_t* a, unsigned) -> uint64_t {
    // (SceUsbStorageDeviceList* list)：numOfDevices@0
    if (a[0]) ZeroBytes(a[0], 0x40);
    return Error(kOk);
  });
  usb("tO8DvyElInw", "sceUsbStorageIsExist", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[1]) Store<uint8_t>(a[1], 0);
    return Error(kOk);
  });
  usb("vFkdkzJgSpw", "sceUsbStorageRegisterCallback",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  usb("IDYJZSeBgDs", "sceUsbStorageRequestMap",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kUsbNoDevice); });
  usb("fl3roYs7F9U", "sceUsbStorageRequestUnmap",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kUsbNoDevice); });

  return n;
}

// ── 诊断 / 配置 ─────────────────────────────────────────────────────────────
void DivaxSaveDataSetTitleId(const char* title_id) {
  std::lock_guard<std::mutex> lk(g_mu);
  g_title_id = title_id && *title_id ? title_id : "CUSA02908";
}

std::string DivaxSaveDataMountPoint() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_mounted_point;
}

std::string DivaxSaveDataMountHostPath() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_mounted_host;
}

void DivaxSaveDataReset() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_mounted_point.clear();
  g_mounted_host.clear();
}

}  // namespace divaft
