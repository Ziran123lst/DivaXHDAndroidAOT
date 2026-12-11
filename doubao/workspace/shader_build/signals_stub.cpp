// host 独立构建桩：Core::SignalDispatch 的最小实现。
// shadPS4 原版 core/signals.cpp 依赖 Core::Emulator（完整模拟器），离线 shader
// 翻译不会触发缺页/非法指令信号；这里提供构造/析构/注册分发的空实现即可链接。
// 真机运行时由完整 shadPS4 提供真实实现。
#include "core/signals.h"

namespace Core {

SignalDispatch::SignalDispatch() = default;
SignalDispatch::~SignalDispatch() = default;

void SignalDispatch::RemoveHandlers() {
    access_violation_handlers.clear();
    illegal_instruction_handlers.clear();
}

bool SignalDispatch::DispatchAccessViolation(void* context, void* fault_address) const {
    for (const auto& entry : access_violation_handlers) {
        if (entry.handler(context, fault_address)) {
            return true;
        }
    }
    return false;
}

bool SignalDispatch::DispatchIllegalInstruction(void* context) const {
    for (const auto& entry : illegal_instruction_handlers) {
        if (entry.handler(context)) {
            return true;
        }
    }
    return false;
}

}  // namespace Core
