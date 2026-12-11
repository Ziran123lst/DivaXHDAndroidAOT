// divax-port — NP / 网络类 HLE（DIVA X / CUSA02908，58 个导入）
//
// 覆盖：libSceNpManager (13) + NpTus (23) + NpTrophy (7) + NetCtl (4) + Net (3)
//      + Ssl (2) + Http (2) + SigninDialog (4)
//
// 关键取舍：**不做假的在线身份**。没有 PSN 登录就没有 userId/在线存档/奖杯同步，
// 因此 NpManager 报"已登出"（0x80550006），NpTus 的数据操作一律返回同一错误。
// 这样 DIVA X 会走离线分支（本地存档 + 本地成绩），而不是卡在等待网络回调。
//
// 奖杯在本机侧仍是"真"的：上下文/句柄/解锁状态维护在内存表里，可查询、可重复读，
// 只是不同步到 PSN。NetCtl 报"已联网"，避免启动器把网络当作前置条件。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_np_divax.h"

#include "divaft/hle_common.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace divaft {
namespace {

constexpr int32_t kOk = 0;
constexpr int32_t kSignedOut = static_cast<int32_t>(0x80550006);
constexpr int32_t kInvalidArgument = static_cast<int32_t>(0x80550003);
constexpr int32_t kRequestNotFound = static_cast<int32_t>(0x80550014);

// 请求句柄表（CreateRequest / CreateAsyncRequest 共用）
std::mutex g_mu;
std::unordered_set<int32_t> g_requests;
std::unordered_set<int32_t> g_async_requests;
std::unordered_set<int32_t> g_trophy_contexts;
std::unordered_set<int32_t> g_trophy_handles;
std::unordered_set<int32_t> g_unlocked_trophies;
std::unordered_set<int32_t> g_tus_title_ctx;
int32_t g_next_handle = 0x100;

int32_t NewHandle() {
  return ++g_next_handle;
}

// 在线存档（TUS）全部操作在离线环境下的统一回答。
HleFn TusOffline(const char* name) {
  const std::string label = name;
  return [label](const uint64_t*, unsigned) -> uint64_t {
    static std::mutex log_mu;
    static std::unordered_map<std::string, bool> logged;
    {
      std::lock_guard<std::mutex> lk(log_mu);
      if (!logged[label]) {
        logged[label] = true;
        std::fprintf(stderr, "[HLE] %s: 无 PSN 登录，返回 SIGNED_OUT\n", label.c_str());
      }
    }
    return Error(kSignedOut);
  };
}

}  // namespace

size_t RegisterNpDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto np = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceNpManager", name, std::move(fn));
    ++n;
  };
  auto tus = [&](const char* nid, const char* name) {
    wire.Register(nid, "libSceNpTus", name, TusOffline(name));
    ++n;
  };
  auto trophy = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceNpTrophy", name, std::move(fn));
    ++n;
  };
  auto netctl = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceNetCtl", name, std::move(fn));
    ++n;
  };
  auto net = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceNet", name, std::move(fn));
    ++n;
  };
  auto ssl = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceSsl", name, std::move(fn));
    ++n;
  };
  auto http = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceHttp", name, std::move(fn));
    ++n;
  };
  auto signin = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceSigninDialog", name, std::move(fn));
    ++n;
  };

  // ── libSceNpManager ──────────────────────────────────────────────────────
  np("eQH7nWPcAgc", "sceNpGetState", [](const uint64_t* a, unsigned) -> uint64_t {
    // (userId, SceNpState* state)：0 = 已登出
    if (a[1]) Store<int32_t>(a[1], 0);
    return Error(kOk);
  });
  np("XDncXQIJUSk", "sceNpGetOnlineId", [](const uint64_t* a, unsigned) -> uint64_t {
    // (userId, SceNpOnlineId*)：SceNpOnlineId = { char data[16]; char term; char pad[3]; }
    if (!a[1]) return Error(kInvalidArgument);
    ZeroBytes(a[1], 20);
    const char kId[] = "divax";
    StoreBytes(a[1], kId, sizeof(kId) - 1);
    return Error(kOk);
  });
  np("2rsFmlGWleQ", "sceNpCheckNpAvailability", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kSignedOut);
  });
  np("ilwLM4zOmu4", "sceNpGetParentalControlInfo",
     [](const uint64_t* a, unsigned) -> uint64_t {
       // (userId, age*, bool* restricted)
       if (a[1]) Store<int32_t>(a[1], 18);
       if (a[2]) Store<uint8_t>(a[2], 0);
       return Error(kOk);
     });
  np("A2CQ3kgSopQ", "sceNpSetContentRestriction",
     [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  np("GpLQDNKICac", "sceNpCreateRequest", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t id = NewHandle();
    g_requests.insert(id);
    (void)a;
    return static_cast<uint64_t>(id);
  });
  np("eiqMCt9UshI", "sceNpCreateAsyncRequest", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t id = NewHandle();
    g_async_requests.insert(id);
    (void)a;
    return static_cast<uint64_t>(id);
  });
  np("S7QTn72PrDw", "sceNpDeleteRequest", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t id = AsI32(a[0]);
    g_requests.erase(id);
    g_async_requests.erase(id);
    return Error(kOk);
  });
  np("uqcPJLWL08M", "sceNpPollAsync", [](const uint64_t* a, unsigned) -> uint64_t {
    // (reqId, int* result)：无真实网络，异步请求立即"完成"，result=0
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_async_requests.count(AsI32(a[0]))) return Error(kRequestNotFound);
    if (a[1]) Store<int32_t>(a[1], 0);
    return 1;  // 1 = 已完成
  });
  np("jyi5p9XWUSs", "sceNpWaitAsync", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_async_requests.count(AsI32(a[0]))) return Error(kRequestNotFound);
    if (a[2]) Store<int32_t>(a[2], 0);
    return Error(kOk);
  });

  // ── libSceNpTus：离线一律 SIGNED_OUT ─────────────────────────────────────
  tus("2eq1bMwgZYo", "sceNpTusAbortRequest");
  tus("BIkMmUfNKWM", "sceNpTusCreateNpTitleCtx");
  tus("H3uq7x0sZOI", "sceNpTusDeleteNpTitleCtx");
  tus("cRVmNrJDbG8", "sceNpTusAddAndGetVariable");
  tus("ukr6FBSrkJw", "sceNpTusAddAndGetVariableVUser");
  tus("0DT5bP6YzBo", "sceNpTusDeleteMultiSlotData");
  tus("xutwCvsydkk", "sceNpTusDeleteMultiSlotDataVUser");
  tus("mYhbiRtkE1Y", "sceNpTusDeleteMultiSlotVariable");
  tus("o02Mtf8G6V0", "sceNpTusDeleteMultiSlotVariableVUser");
  tus("XOzszO4ONWU", "sceNpTusGetData");
  tus("GQHCksS7aLs", "sceNpTusGetDataVUser");
  tus("pgcNwFHoOL4", "sceNpTusGetMultiSlotDataStatus");
  tus("NGCeFUl5ckM", "sceNpTusGetMultiSlotDataStatusVUser");
  tus("F+eQlfcka98", "sceNpTusGetMultiSlotVariable");
  tus("uFxVYJEkcmc", "sceNpTusGetMultiSlotVariableVUser");
  tus("4NrufkNCkiE", "sceNpTusSetData");
  tus("+RhzSuuXwxo", "sceNpTusSetDataVUser");
  tus("c6aYoa47YgI", "sceNpTusSetMultiSlotVariable");
  tus("1Cz0hTJFyh4", "sceNpTusSetMultiSlotVariableVUser");
  tus("ukC55HsotJ4", "sceNpTusTryAndSetVariable");
  tus("3bh2aBvvmvM", "sceNpTusCreateRequest");
  tus("CcIH40dYS88", "sceNpTusDeleteRequest");

  // ── libSceNpTrophy：本机侧真实现（不同步 PSN）────────────────────────────
  trophy("XbkjbobZlCY", "sceNpTrophyCreateContext", [](const uint64_t* a, unsigned) -> uint64_t {
    // (SceNpTrophyContext* ctx, userId, serviceLabel, options)
    if (!a[0]) return Error(kInvalidArgument);
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t id = NewHandle();
    g_trophy_contexts.insert(id);
    Store<int32_t>(a[0], id);
    return Error(kOk);
  });
  trophy("E1Wrwd07Lr8", "sceNpTrophyDestroyContext", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_trophy_contexts.erase(AsI32(a[0]));
    return Error(kOk);
  });
  trophy("TJCAxto9SEU", "sceNpTrophyRegisterContext", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_trophy_contexts.count(AsI32(a[0]))) return Error(kInvalidArgument);
    return Error(kOk);
  });
  trophy("q7U6tEAQf7c", "sceNpTrophyCreateHandle", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[0]) return Error(kInvalidArgument);
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t id = NewHandle();
    g_trophy_handles.insert(id);
    Store<int32_t>(a[0], id);
    return Error(kOk);
  });
  trophy("GNcF4oidY0Y", "sceNpTrophyDestroyHandle", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_trophy_handles.erase(AsI32(a[0]));
    return Error(kOk);
  });
  trophy("28xmRUFao68", "sceNpTrophyUnlockTrophy", [](const uint64_t* a, unsigned) -> uint64_t {
    // (ctx, handle, trophyId, SceNpTrophyId* platinumId)
    const int32_t trophy_id = AsI32(a[2]);
    {
      std::lock_guard<std::mutex> lk(g_mu);
      if (!g_trophy_contexts.count(AsI32(a[0]))) return Error(kInvalidArgument);
      g_unlocked_trophies.insert(trophy_id);
    }
    if (a[3]) Store<int32_t>(a[3], -1);  // 未触发白金
    return Error(kOk);
  });
  trophy("LHuSmO3SLd8", "sceNpTrophyGetTrophyUnlockState",
         [](const uint64_t* a, unsigned) -> uint64_t {
           // (ctx, handle, SceNpTrophyFlagArray* flags, uint32_t* count)
           // 注意是 4 个参数：flags 在 a[2]、count 在 a[3]（早先按 5 参写成 a[3]/a[4]，
           // 结果 count 恒为 0，解锁状态永远读不出来）。
           const int32_t count = static_cast<int32_t>(a[3] ? Load<uint32_t>(a[3]) : 0);
           if (a[2]) {
             const uint32_t bytes = static_cast<uint32_t>(count + 7) / 8;
             ZeroBytes(a[2], bytes ? bytes : 8);
             std::lock_guard<std::mutex> lk(g_mu);
             for (int32_t i = 0; i < count; ++i) {
               if (g_unlocked_trophies.count(i)) {
                 const uint8_t bit = static_cast<uint8_t>(1u << (i & 7));
                 const uint8_t cur = Load<uint8_t>(a[2] + i / 8);
                 Store<uint8_t>(a[2] + i / 8, static_cast<uint8_t>(cur | bit));
               }
             }
           }
           return Error(kOk);
         });

  // ── libSceNetCtl ─────────────────────────────────────────────────────────
  netctl("gky0+oaNM4k", "sceNetCtlInit", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  netctl("Z4wwCFiBELQ", "sceNetCtlTerm", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  netctl("uBPlr0lbuiI", "sceNetCtlGetState", [](const uint64_t* a, unsigned) -> uint64_t {
    // SCE_NETCTL_STATE_CONNECTED = 1：宿主有网络，报"已连接"避免启动器阻塞
    if (a[0]) Store<int32_t>(a[0], 1);
    return Error(kOk);
  });
  netctl("iQw3iQPhvUQ", "sceNetCtlCheckCallback",
         [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });

  // ── libSceNet ────────────────────────────────────────────────────────────
  net("dgJBaeJnGpo", "sceNetPoolCreate", [](const uint64_t* a, unsigned) -> uint64_t {
    // (name, size, flags, SceNetPoolId* pool)：用宿主 malloc 模拟内存池
    if (a[3]) {
      void* p = std::malloc(static_cast<size_t>(a[1]));
      Store<uint64_t>(a[3], reinterpret_cast<uint64_t>(p));
    }
    return Error(kOk);
  });

  // ── libSceSsl / libSceHttp：只提供初始化句柄 ──────────────────────────────
  ssl("hdpVEUDFW3s", "sceSslInit", [](const uint64_t* a, unsigned) -> uint64_t {
    static int32_t ctx = 1;
    if (a[1]) Store<uint64_t>(a[1], reinterpret_cast<uint64_t>(&ctx));
    return Error(kOk);
  });
  http("A9cVMUtEp4Y", "sceHttpInit", [](const uint64_t* a, unsigned) -> uint64_t {
    static int32_t ctx = 1;
    if (a[2]) Store<uint64_t>(a[2], reinterpret_cast<uint64_t>(&ctx));
    return Error(kOk);
  });

  // ── libSceSigninDialog：无 UI，立即"已结束" ──────────────────────────────
  signin("mlYGfmqE3fQ", "sceSigninDialogInitialize",
         [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  signin("JlpJVoRWv7U", "sceSigninDialogOpen", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  signin("LXlmS6PvJdU", "sceSigninDialogTerminate",
         [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  signin("Bw31liTFT3A", "sceSigninDialogUpdateStatus",
         [](const uint64_t*, unsigned) -> uint64_t { return 0; });  // 0 = FINISHED

  return n;
}

// ── 诊断 ────────────────────────────────────────────────────────────────────
size_t DivaxNpUnlockedTrophyCount() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_unlocked_trophies.size();
}

size_t DivaxNpLiveRequestCount() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_requests.size() + g_async_requests.size();
}

void DivaxNpReset() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_requests.clear();
  g_async_requests.clear();
  g_trophy_contexts.clear();
  g_trophy_handles.clear();
  g_unlocked_trophies.clear();
  g_tus_title_ctx.clear();
}

}  // namespace divaft
