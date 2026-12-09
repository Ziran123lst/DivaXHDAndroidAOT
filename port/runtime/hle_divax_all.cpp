// divax-port — DIVA X HLE 统一注册入口
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_divax_all.h"

#include "divaft/hle_audio_divax.h"
#include "divaft/hle_codec_divax.h"
#include "divaft/hle_fios_divax.h"
#include "divaft/hle_gnm_divax.h"
#include "divaft/hle_kernel_divax.h"
#include "divaft/hle_libc_divax.h"
#include "divaft/hle_np_divax.h"
#include "divaft/hle_pad_userservice_divax.h"
#include "divaft/hle_posix_divax.h"
#include "divaft/hle_rtc_sysmodule_divax.h"
#include "divaft/hle_storage_divax.h"
#include "divaft/hle_ui_divax.h"
#include "divaft/hle_unknown_divax.h"
#include "divaft/hle_videoout_system_divax.h"
#include "divaft/hle_vr_divax.h"

namespace divaft {

size_t RegisterAllDivaxHle(HleWire& wire, DivaxPadSource pad_source,
                           DivaxVideoBackend* backend) {
  // 合计 606 个 NID，正好覆盖契约中全部非 bundled 导入（见 test_hle_coverage）。
  return RegisterPosixDivaxHle(wire)             // 23
       + RegisterRtcDivaxHle(wire)               // 7
       + RegisterSysmoduleDivaxHle(wire)         // 3
       + RegisterPadDivaxHle(wire, pad_source)    // 6
       + RegisterUserServiceDivaxHle(wire)       // 4
       + RegisterGraphicsDivaxHle(wire, backend) // 16 VideoOut + 6 Gnm 提交
       + RegisterSystemServiceDivaxHle(wire)     // 4
       + RegisterFiosDivaxHle(wire)              // 22
       + RegisterKernelDivaxHle(wire)            // 49
       + RegisterLibcDivaxHle(wire)              // 112
       + RegisterGnmDivaxHle(wire)               // 100
       + RegisterStorageDivaxHle(wire)           // 42
       + RegisterNpDivaxHle(wire)                // 50
       + RegisterAudioDivaxHle(wire)             // 26
       + RegisterCodecDivaxHle(wire)             // 27
       + RegisterUiDivaxHle(wire)                // 20
       + RegisterVrDivaxHle(wire)                // 47
       + RegisterUnknownDivaxHle(wire);          // 42（语义未知，记录型）
}

}  // namespace divaft
