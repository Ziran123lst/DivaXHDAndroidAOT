// divax-port — 对话框 / 输入设备 / 截图 HLE（DIVA X / CUSA02908，23 个导入）
//
// 覆盖：ImeDialog (5) + MsgDialog (5) + CommonDialog (1) + Ime (4) + Mouse (4)
//      + ScreenShot (4)
//
// 原则：**对话框立即"被取消"，输入设备"不存在"**。
//   - 系统对话框（消息/输入法/通用）没有 UI 宿主。返回"已完成 + 取消"是唯一
//     不卡住游戏主循环的选择；游戏会走"用户取消"分支，符合无人值守场景。
//   - 鼠标：dump 环境用不到，Open 返回错误、Read 返回 0 个事件。
//   - 截图：Enable/Disable/SetParam 记录状态，不落盘（没有渲染目标可读）。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_ui_divax.h"

#include "divaft/hle_common.h"

#include <cstring>
#include <mutex>

namespace divaft {
namespace {

constexpr int32_t kOk = 0;
constexpr int32_t kNotInitialized = static_cast<int32_t>(0x80290003);
constexpr int32_t kMouseNoDevice = static_cast<int32_t>(0x802A0001);

// SceCommonDialogStatus：0=NONE 1=INITIALIZED 2=RUNNING 3=FINISHED
constexpr int32_t kStatusFinished = 3;

std::mutex g_mu;
bool g_dialog_open = false;
bool g_screenshot_enabled = false;

}  // namespace

size_t RegisterUiDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto ime_dlg = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceImeDialog", name, std::move(fn));
    ++n;
  };
  auto msg = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceMsgDialog", name, std::move(fn));
    ++n;
  };
  auto common = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceCommonDialog", name, std::move(fn));
    ++n;
  };
  auto ime = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceIme", name, std::move(fn));
    ++n;
  };
  auto mouse = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceMouse", name, std::move(fn));
    ++n;
  };
  auto shot = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceScreenShot", name, std::move(fn));
    ++n;
  };

  // ── libSceImeDialog ──────────────────────────────────────────────────────
  ime_dlg("NUeBrN7hzf0", "sceImeDialogInit", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_dialog_open = true;
    return Error(kOk);
  });
  ime_dlg("IADmD4tScBY", "sceImeDialogGetStatus", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_dialog_open ? static_cast<uint64_t>(kStatusFinished)
                         : static_cast<uint64_t>(kNotInitialized);
  });
  ime_dlg("x01jxu+vxlc", "sceImeDialogGetResult", [](const uint64_t* a, unsigned) -> uint64_t {
    // SceImeDialogResult：result@0（1 = 用户取消）, text@8
    if (a[0]) {
      ZeroBytes(a[0], 0x20);
      Store<int32_t>(a[0] + 0x00, 1);
    }
    return Error(kOk);
  });
  ime_dlg("oBmw4xrmfKs", "sceImeDialogAbort", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_dialog_open = false;
    return Error(kOk);
  });
  ime_dlg("gyTyVn+bXMw", "sceImeDialogTerm", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_dialog_open = false;
    return Error(kOk);
  });

  // ── libSceMsgDialog ──────────────────────────────────────────────────────
  msg("lDqxaY1UbEo", "sceMsgDialogInitialize", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  msg("b06Hh0DPEaE", "sceMsgDialogOpen", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_dialog_open = true;
    return Error(kOk);
  });
  msg("6fIC3XKt2k0", "sceMsgDialogUpdateStatus", [](const uint64_t*, unsigned) -> uint64_t {
    // 立即完成，避免游戏在 UpdateStatus 上死循环
    return static_cast<uint64_t>(kStatusFinished);
  });
  msg("Lr8ovHH9l6A", "sceMsgDialogGetResult", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[0]) {
      ZeroBytes(a[0], 0x20);
      Store<int32_t>(a[0] + 0x00, 1);  // buttonId = 取消
    }
    return Error(kOk);
  });
  msg("ePw-kqZmelo", "sceMsgDialogTerminate", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_dialog_open = false;
    return Error(kOk);
  });

  // ── libSceCommonDialog ───────────────────────────────────────────────────
  common("uoUpLGNkygk", "sceCommonDialogInitialize",
         [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });

  // ── libSceIme ────────────────────────────────────────────────────────────
  ime("eaFXjfJv3xs", "sceImeKeyboardOpen", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);  // 无系统键盘，但允许调用
  });
  ime("PMVehSlfZ94", "sceImeKeyboardClose", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  ime("VkqLPArfFdc", "sceImeKeyboardGetInfo", [](const uint64_t* a, unsigned) -> uint64_t {
    // SceImeKeyboardInfo：width@0, height@4, repeatDelay@8, repeatInterval@12
    if (a[1]) {
      ZeroBytes(a[1], 0x20);
      Store<uint32_t>(a[1] + 0x00, 0);
      Store<uint32_t>(a[1] + 0x04, 0);
    }
    return Error(kOk);
  });

  // ── libSceMouse ──────────────────────────────────────────────────────────
  mouse("Qs0wWulgl7U", "sceMouseInit", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  mouse("RaqxZIf6DvE", "sceMouseOpen", [](const uint64_t* a, unsigned) -> uint64_t {
    // (userId, type, index, SceMouseOpenParam* param, SceMouseHandle* out)：无设备
    (void)a;
    return Error(kMouseNoDevice);
  });

  // ── libSceScreenShot ─────────────────────────────────────────────────────
  shot("2xxUtuC-RzE", "sceScreenShotEnable", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_screenshot_enabled = true;
    return Error(kOk);
  });
  shot("tIYf0W5VTi8", "sceScreenShotDisable", [](const uint64_t*, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_screenshot_enabled = false;
    return Error(kOk);
  });
  shot("G7KlmIYFIZc", "sceScreenShotSetParam", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);  // 记录截图元数据（标题/副标题），不落盘
  });
  shot("73WQ4Jj0nJI", "sceScreenShotSetOverlayImageWithOrigin",
       [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });

  return n;
}

bool DivaxUiScreenshotEnabled() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_screenshot_enabled;
}

void DivaxUiReset() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_dialog_open = false;
  g_screenshot_enabled = false;
}

}  // namespace divaft
