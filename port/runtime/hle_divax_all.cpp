// divax-port — DIVA X HLE 统一注册入口
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_divax_all.h"

#include "divaft/hle_audio_divax.h"
#include "divaft/hle_codec_divax.h"
#include "divaft/hle_eboot_gap_divax.h"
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

DivaxHleRegistration RegisterAllDivaxHleEx(HleWire& wire, DivaxPadSource pad_source,
                                           DivaxVideoBackend* backend, bool with_pm4,
                                           DivaxPm4RecordingBackend::Mapper mapper) {
  DivaxHleRegistration out;
  const size_t before = wire.registered();

  // 图形入口：with_pm4 时保留装饰器供链路查询；两个入口注册同一组 NID。
  if (with_pm4) out.recorder = RegisterGraphicsDivaxHleWithPm4(wire, backend, std::move(mapper));
  else RegisterGraphicsDivaxHle(wire, backend);

  // 其余 17 个模块，与 RegisterAllDivaxHle 共用同一清单。
  RegisterPosixDivaxHle(wire);
  RegisterRtcDivaxHle(wire);
  RegisterSysmoduleDivaxHle(wire);
  RegisterPadDivaxHle(wire, pad_source);
  RegisterUserServiceDivaxHle(wire);
  RegisterSystemServiceDivaxHle(wire);
  RegisterFiosDivaxHle(wire);
  RegisterKernelDivaxHle(wire);
  RegisterLibcDivaxHle(wire);
  RegisterGnmDivaxHle(wire);
  RegisterStorageDivaxHle(wire);
  RegisterNpDivaxHle(wire);
  RegisterAudioDivaxHle(wire);
  RegisterCodecDivaxHle(wire);
  RegisterUiDivaxHle(wire);
  RegisterVrDivaxHle(wire);
  RegisterUnknownDivaxHle(wire);
  RegisterEbootGapDivaxHle(wire);  // 34 个契约外 gap NID（记录型）

  out.bindings = wire.registered() - before;  // wire 用 nid 去重，实测净增即绑定数
  return out;
}

size_t RegisterAllDivaxHle(HleWire& wire, DivaxPadSource pad_source,
                           DivaxVideoBackend* backend) {
  // 606 个契约内 NID（覆盖契约全部非 bundled 导入）+ 34 个契约外 gap NID = 640。
  // gap 是 eboot 实际导入但契约遗漏的（见 hle_eboot_gap_divax.h / data/eboot_gap.tsv）。
  return RegisterPosixDivaxHle(wire)             // 23
       + RegisterRtcDivaxHle(wire)               // 7
       + RegisterSysmoduleDivaxHle(wire)         // 3
       + RegisterPadDivaxHle(wire, pad_source)   // 6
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
       + RegisterUnknownDivaxHle(wire)           // 42（语义未知，记录型）
       + RegisterEbootGapDivaxHle(wire);         // 34（契约外 gap，记录型）
}

}  // namespace divaft
