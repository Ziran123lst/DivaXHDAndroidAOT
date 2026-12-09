// divax-port — DIVA X HLE 统一注册入口
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_divax_all.h"

#include "divaft/hle_posix_divax.h"
#include "divaft/hle_rtc_sysmodule_divax.h"
#include "divaft/hle_pad_userservice_divax.h"
#include "divaft/hle_fios_divax.h"
#include "divaft/hle_videoout_system_divax.h"

namespace divaft {

size_t RegisterAllDivaxHle(HleWire& wire, DivaxPadSource pad_source,
                           DivaxVideoBackend* backend) {
  return RegisterPosixDivaxHle(wire)
       + RegisterRtcDivaxHle(wire)
       + RegisterSysmoduleDivaxHle(wire)
       + RegisterPadDivaxHle(wire, pad_source)
       + RegisterUserServiceDivaxHle(wire)
       + RegisterGraphicsDivaxHle(wire, backend)
       + RegisterSystemServiceDivaxHle(wire)
       + RegisterFiosDivaxHle(wire);
}

}  // namespace divaft
