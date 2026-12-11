// divax-port — guest 函数回调钩子
//
// HLE 里有一批函数需要"回调 guest 代码"：qsort 的比较器、Fios 的异步完成回调、
// 对话框的关闭回调、pthread 的线程入口。它们不能由 HLE 自己执行，必须回到
// guest 解释/重编译后的代码里。
//
// runtime 在初始化时注入一个调用器（通常是 GuestBridge::CallGuest 的包装），
// HLE 只依赖这个函数指针，因此本机测试也能注入假实现。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>

namespace divaft {

// fn 为 guest 函数地址，args 为整数参（最多 6 个走寄存器，其余由调用器压栈）。
using DivaxGuestInvoke = uint64_t (*)(uint64_t fn, const uint64_t* args, unsigned count);

// 注入调用器；传 nullptr 表示卸载。
void DivaxSetGuestInvoke(DivaxGuestInvoke fn);

// 调用 guest 函数；未注入时返回 0（并置"未注入"标记供诊断）。
uint64_t DivaxInvokeGuest(uint64_t fn, const uint64_t* args, unsigned count);

// 诊断：是否已注入。
bool DivaxHasGuestInvoke();

}  // namespace divaft
