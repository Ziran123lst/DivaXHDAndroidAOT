// divax-port — libSceRtc + libSceSysmodule HLE（DIVA X / CUSA02908）
//
// NID 来自 DIVA X 导入分析。语义参考 shadPS4 src/core/libraries/rtc/ 与 sysmodule/，
// 用宿主标准库实现，不依赖 FEX/shadPS4，可本机编译测试。
//
// PS4 RTC：
//   OrbisRtcTick { u64 tick }       —— 1601-01-01 起算的微秒数
//   UNIX_EPOCH_TICKS = 0xdcbffeff2bc000
//   OrbisRtcDateTime { u16 year,month,day,hour,minute,second; u32 microsecond }
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_rtc_sysmodule_divax.h"

#include <ctime>
#include <cstdint>
#include <mutex>
#include <unordered_set>

namespace divaft {
namespace {

constexpr int64_t UNIX_EPOCH_TICKS = 0xdcbffeff2bc000LL;
constexpr int ORBIS_OK = 0;
// PS4 错误码是 32 位有符号负数，返回时用 int32 位模式零/符号扩展到 uint64。
constexpr int32_t ORBIS_RTC_ERROR_INVALID_POINTER = static_cast<int32_t>(0x80B50002);

// guest 中的 RtcTick / RtcDateTime 布局（小端，与 PS4 x86-64 一致）
struct RtcTick {
  uint64_t tick;
};
struct RtcDateTime {
  uint16_t year, month, day, hour, minute, second;
  uint32_t microsecond;
};

// tick(1601 微秒) -> UTC broken-down time
void tick_to_utc(uint64_t tick, std::tm& out) {
  int64_t unix_us = static_cast<int64_t>(tick) - UNIX_EPOCH_TICKS;
  time_t sec = static_cast<time_t>(unix_us / 1000000);
  gmtime_r(&sec, &out);
}

// UTC broken-down time -> tick(1601 微秒)
uint64_t utc_to_tick(const std::tm& t) {
  std::tm copy = t;
  time_t sec = timegm(&copy);
  return static_cast<uint64_t>(static_cast<int64_t>(sec) * 1000000 + UNIX_EPOCH_TICKS);
}

std::mutex g_sysmod_mu;
std::unordered_set<uint32_t> g_loaded_modules;

}  // namespace

size_t RegisterRtcDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto reg = [&](const char* nid, HleFn fn) {
    wire.Register(nid, "libSceRtc", nid, std::move(fn));
    ++n;
  };

  // sceRtcGetCurrentTick(pTick)
  reg("18B2NS1y9UU", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* t = reinterpret_cast<RtcTick*>(a[0]);
    if (!t) return static_cast<uint64_t>(static_cast<int64_t>(ORBIS_RTC_ERROR_INVALID_POINTER));
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    t->tick = static_cast<uint64_t>(ts.tv_nsec / 1000 + ts.tv_sec * 1000000LL + UNIX_EPOCH_TICKS);
    return ORBIS_OK; });

  // sceRtcGetCurrentNetworkTick(pTick) —— 本机无网络时间，退回本地时钟
  reg("zO9UL3qIINQ", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* t = reinterpret_cast<RtcTick*>(a[0]);
    if (!t) return static_cast<uint64_t>(static_cast<int64_t>(ORBIS_RTC_ERROR_INVALID_POINTER));
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    t->tick = static_cast<uint64_t>(ts.tv_nsec / 1000 + ts.tv_sec * 1000000LL + UNIX_EPOCH_TICKS);
    return ORBIS_OK; });

  // sceRtcSetTick(pTime, pTick) —— tick -> DateTime(UTC)
  reg("ueega6v3GUw", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* dt = reinterpret_cast<RtcDateTime*>(a[0]);
    auto* tk = reinterpret_cast<RtcTick*>(a[1]);
    if (!dt || !tk) return static_cast<uint64_t>(static_cast<int64_t>(ORBIS_RTC_ERROR_INVALID_POINTER));
    std::tm t{};
    tick_to_utc(tk->tick, t);
    dt->year = static_cast<uint16_t>(t.tm_year + 1900);
    dt->month = static_cast<uint16_t>(t.tm_mon + 1);
    dt->day = static_cast<uint16_t>(t.tm_mday);
    dt->hour = static_cast<uint16_t>(t.tm_hour);
    dt->minute = static_cast<uint16_t>(t.tm_min);
    dt->second = static_cast<uint16_t>(t.tm_sec);
    dt->microsecond = static_cast<uint32_t>((tk->tick % 1000000));
    return ORBIS_OK; });

  // sceRtcGetTick(pTime, pTick) —— DateTime(UTC) -> tick
  reg("8w-H19ip48I", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* dt = reinterpret_cast<RtcDateTime*>(a[0]);
    auto* tk = reinterpret_cast<RtcTick*>(a[1]);
    if (!dt || !tk) return static_cast<uint64_t>(static_cast<int64_t>(ORBIS_RTC_ERROR_INVALID_POINTER));
    std::tm t{};
    t.tm_year = static_cast<int>(dt->year) - 1900;
    t.tm_mon = static_cast<int>(dt->month) - 1;
    t.tm_mday = dt->day;
    t.tm_hour = dt->hour;
    t.tm_min = dt->minute;
    t.tm_sec = dt->second;
    tk->tick = utc_to_tick(t) + dt->microsecond;
    return ORBIS_OK; });

  // sceRtcGetTime_t(pTime, llTime) —— DateTime -> Unix 秒
  reg("BtqmpTRXHgk", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* dt = reinterpret_cast<RtcDateTime*>(a[0]);
    auto* out = reinterpret_cast<int64_t*>(a[1]);
    if (!dt || !out) return static_cast<uint64_t>(static_cast<int64_t>(ORBIS_RTC_ERROR_INVALID_POINTER));
    std::tm t{};
    t.tm_year = static_cast<int>(dt->year) - 1900;
    t.tm_mon = static_cast<int>(dt->month) - 1;
    t.tm_mday = dt->day;
    t.tm_hour = dt->hour;
    t.tm_min = dt->minute;
    t.tm_sec = dt->second;
    *out = static_cast<int64_t>(timegm(&t));
    return ORBIS_OK; });

  // sceRtcSetTime_t(pTime, llTime) —— Unix 秒 -> DateTime
  reg("bDEVVP4bTjQ", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* dt = reinterpret_cast<RtcDateTime*>(a[0]);
    if (!dt) return static_cast<uint64_t>(static_cast<int64_t>(ORBIS_RTC_ERROR_INVALID_POINTER));
    time_t sec = static_cast<time_t>(static_cast<int64_t>(a[1]));
    std::tm t{};
    gmtime_r(&sec, &t);
    dt->year = static_cast<uint16_t>(t.tm_year + 1900);
    dt->month = static_cast<uint16_t>(t.tm_mon + 1);
    dt->day = static_cast<uint16_t>(t.tm_mday);
    dt->hour = static_cast<uint16_t>(t.tm_hour);
    dt->minute = static_cast<uint16_t>(t.tm_min);
    dt->second = static_cast<uint16_t>(t.tm_sec);
    dt->microsecond = 0;
    return ORBIS_OK; });

  // sceRtcConvertLocalTimeToUtc(pTickLocal, pTickUtc)
  reg("8Yr143yEnRo", [](const uint64_t* a, unsigned) -> uint64_t {
    auto* loc = reinterpret_cast<RtcTick*>(a[0]);
    auto* utc = reinterpret_cast<RtcTick*>(a[1]);
    if (!loc || !utc) return static_cast<uint64_t>(static_cast<int64_t>(ORBIS_RTC_ERROR_INVALID_POINTER));
    // 用本地时区与 UTC 的差值换算
    int64_t unix_us = static_cast<int64_t>(loc->tick) - UNIX_EPOCH_TICKS;
    time_t sec = static_cast<time_t>(unix_us / 1000000);
    std::tm lt{}, gt{};
    localtime_r(&sec, &lt);
    gmtime_r(&sec, &gt);
    time_t lt_t = mktime(&lt), gt_t = timegm(&gt);
    int64_t offset_us = static_cast<int64_t>(lt_t - gt_t) * 1000000;
    utc->tick = static_cast<uint64_t>(static_cast<int64_t>(loc->tick) - offset_us);
    return ORBIS_OK; });

  return n;
}

size_t RegisterSysmoduleDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto reg = [&](const char* nid, HleFn fn) {
    wire.Register(nid, "libSceSysmodule", nid, std::move(fn));
    ++n;
  };

  // sceSysmoduleLoadModule(id) —— 本机无真实模块加载，记录为已加载
  reg("g8cM39EUZ6o", [](const uint64_t* a, unsigned) -> uint64_t {
    uint32_t id = static_cast<uint32_t>(a[0]);
    if (id == 0) return static_cast<uint64_t>(-1);
    std::lock_guard<std::mutex> lk(g_sysmod_mu);
    g_loaded_modules.insert(id);
    return ORBIS_OK; });

  // sceSysmoduleUnloadModule(id)
  reg("eR2bZFAAU0Q", [](const uint64_t* a, unsigned) -> uint64_t {
    uint32_t id = static_cast<uint32_t>(a[0]);
    if (id == 0) return static_cast<uint64_t>(-1);
    std::lock_guard<std::mutex> lk(g_sysmod_mu);
    g_loaded_modules.erase(id);
    return ORBIS_OK; });

  // sceSysmoduleIsLoaded(id) —— 1=已加载, 0=未加载, 负=错误
  reg("fMP5NHUOaMk", [](const uint64_t* a, unsigned) -> uint64_t {
    uint32_t id = static_cast<uint32_t>(a[0]);
    if (id == 0) return static_cast<uint64_t>(-1);
    std::lock_guard<std::mutex> lk(g_sysmod_mu);
    return g_loaded_modules.count(id) ? 1 : 0; });

  return n;
}

}  // namespace divaft
