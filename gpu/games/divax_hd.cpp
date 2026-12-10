// SPDX-License-Identifier: GPL-2.0-or-later
// Project DIVA X HD (CUSA02908). The generic paths run this game; the profile exists so the
// engine recognises the title instead of treating it as unknown. No game-code hooks or dynamic
// writer ranges are known yet — the GPU first-frame work is still on the generic paths (see
// docs/XHD_CUSA02908_PORT_REPORT.md). Fill these in as the X HD rendering path is characterised.
#include "game_profile.h"

namespace Game {

namespace {
constexpr const char* const Serials[] = {"CUSA02908"};
} // namespace

extern const Profile DivaxHDProfile = {
    .name = "DIVA X HD",
    .serials = Serials,
    .install_hooks = nullptr,
    .dynamic_writers = {}, // no known per-frame writer ranges yet; generic paths cover this game
    .buffer_copy_shader = 0,
    .rhythm_60fps = true, // DIVA X is a 60 FPS rhythm title: keep the smooth-60 present path
};

} // namespace Game
