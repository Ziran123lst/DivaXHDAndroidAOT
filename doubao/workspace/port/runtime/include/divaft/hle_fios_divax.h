// divax-port — libSceFios2 文件 IO HLE（DIVA X / CUSA02908）
//
// Fios2 是 PS4 的文件 IO 中间件：FH（文件句柄）/ DH（目录句柄）/ Op（异步操作）/ IOFilter。
// DIVA X 的 eboot 用它读 data/*.farc 与存档，属于启动关键路径。
// 同步接口直接映射宿主 POSIX；异步接口内联完成后返回假 op 句柄（计数表 + 可选 guest 回调）。
//
// 路径映射：guest 的 "/app0" → 宿主游戏根（DivaxFiosSetGameRoot 指定，缺省用环境变量
// DIVAX_GAME_ROOT 或当前工作目录）；其余挂载点由 DivaxFiosMount 显式登记。
//
// 参数约定按官方 SDK 原型取参（fh*/path/dh* 为首参）。参考工程 divaft-aot 的 hle_fios.cpp
// 对 FHOpen/FHClose/FHRead/FHWrite/DHRead/Stat/Delete 多跳了一个首参，与同文件 FHSeek/FHTell
// 的取法自相矛盾；本实现不沿用。首次真机运行用 DivaxFiosSetTrace 打印实参即可定论。
//
// 结构体布局来自参考工程的真机验证实现，其中 SceFiosDirent 条目布局
// （name[256] + type@0x100）仍标注为待校准项，勿当作定论。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "divaft/hle_wire.h"

#include <cstdint>
#include <string>

namespace divaft {

// 异步 op 完成回调：由 runtime 注入，把通知转成一次 guest 函数调用。
// (callback_ctx, op_handle, error, result) 对应 FiosOpAttr 的回调参数。
using DivaxFiosCallback = void (*)(uint64_t ctx, int32_t op, int32_t error, int64_t result);

// 注册 libSceFios2 的 22 个已识别导入（其余 13 个由随附 PRX 提供，无需 HLE）。返回注册条数。
size_t RegisterFiosDivaxHle(HleWire& wire);

// 宿主路径配置。/app0 与已登记挂载点都映射到宿主目录；未匹配的路径原样交给 POSIX。
void DivaxFiosSetGameRoot(const char* host_dir);
void DivaxFiosMount(const char* guest_point, const char* host_dir);

// 把 guest 路径按当前挂载表翻译成宿主路径（libkernel 的 sceKernelOpen/Stat 等共用）。
std::string DivaxFiosMapPath(const std::string& guest_path);

// 注入异步 op 完成回调（可为 nullptr：只记统计，不回调 guest）。
void DivaxFiosSetCallbackInvoker(DivaxFiosCallback cb);

// 调试：每次 HLE 调用后回调，用于首次真机运行核对实参（参数约定/SceFiosDirent 布局）。
using DivaxFiosTrace = void (*)(const char* name, const uint64_t* args, unsigned count,
                                uint64_t ret);
void DivaxFiosSetTrace(DivaxFiosTrace trace);

struct DivaxFiosStats {
  uint64_t opens = 0, opens_failed = 0, reads = 0, writes = 0, dirs = 0, ops = 0, callbacks = 0;
};
DivaxFiosStats DivaxFiosGetStats();

// 测试/诊断用：清空句柄表、挂载点与统计（不关闭已打开宿主 fd 以外的状态）。
void DivaxFiosReset();

}  // namespace divaft
