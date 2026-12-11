// bbport: shadPS4 settings used by the video core, read once from BB_* environment
// variables (defaults match shadPS4 except the pipeline cache, which is on).
#pragma once
#include <algorithm>
#include <cstdlib>
#include <string>
#include "common/types.h"

enum GpuReadbacksMode : int { Disabled, Relaxed, Precise };

class EmulatorSettingsImpl {
public:
    static EmulatorSettingsImpl* GetInstance() { static EmulatorSettingsImpl s; return &s; }
    static bool Flag(const char* name, bool fallback) {
        const char* v = std::getenv(name);
        return v ? (v[0] == '1' || v[0] == 'y' || v[0] == 't') : fallback;
    }
    static long Number(const char* name, long fallback) {
        const char* v = std::getenv(name);
        return v ? std::strtol(v, nullptr, 10) : fallback;
    }
    s32 GetGpuId() { static const auto value = s32(Number("BB_GPU_ID", -1)); return value; }
    u32 GetInternalScreenWidth() { static const auto value = u32(Number("BB_INTERNAL_WIDTH", 1920)); return value; }
    u32 GetInternalScreenHeight() { static const auto value = u32(Number("BB_INTERNAL_HEIGHT", 1080)); return value; }
    std::string GetPresentMode() { const char* v = std::getenv("BB_PRESENT_MODE"); return v ? v : "Mailbox"; }
    int GetRcasAttenuation() { static const auto value = int(Number("BB_RCAS_ATTENUATION", 250)); return value; }
    // bbport: Relaxed by default only for Bloodborne (FaceGen); for Project DIVA FT, GPU readbacks
    // stall the GPU thread (~30% GPU ticks) with no visual benefit, so default to Disabled unless
    // BB_READBACKS is explicitly set.
    u32 GetReadbacksMode() {
        static const auto value = []() -> u32 {
            if (const char* v = std::getenv("BB_READBACKS"); v && *v) {
                return u32(std::strtol(v, nullptr, 10));
            }
            const char* aot = std::getenv("BB_AOT");
            const bool is_bb = aot && (std::string(aot).find("bloodborne") != std::string::npos ||
                                       std::string(aot).find("CUSA03173") != std::string::npos ||
                                       std::string(aot).find("CUSA00900") != std::string::npos);
            return is_bb ? u32(GpuReadbacksMode::Relaxed) : u32(GpuReadbacksMode::Disabled);
        }();
        return value;
    }
    // bbport: uncapped presets (run.sh: BB_VBLANK_HZ=480; 0 means the same): vblank runs at
    // 480 Hz, and a finished frame is presented as soon as it arrives (IsUncappedVblank), not on
    // the next vblank tick. For Project DIVA FT, even when the launcher passes BB_VBLANK_HZ=60,
    // upgrade to 240 Hz uncapped vblank so a 17 ms frame presents immediately instead of stalling
    // a full 16.6 ms down to 30 FPS (DIVA's own 60 FPS loop still paces cleanly at 60.0 FPS).
    u32 GetVblankFrequency() {
        static const u32 value = [] {
            const char* v = std::getenv("BB_VBLANK_HZ");
            if (v && std::string(v) == "force60") {
                return 60u;
            }
            const long hz = Number("BB_VBLANK_HZ", 240);
            if (hz <= 0) {
                return 480u;
            }
            if (hz == 60) {
                return 240u;
            }
            return u32(hz);
        }();
        return value;
    }
    /// Vblank faster than any fixed-timestep preset (above 120 Hz, or 0): flips at once.
    bool IsUncappedVblank() {
        static const bool value = [this] {
            const u32 hz = GetVblankFrequency();
            return hz == 0 || hz > 120;
        }();
        return value;
    }
    /// Frames per second the present thread lets through; 0 = no limit (BB_FPS_LIMIT).
    u32 GetFrameLimit() {
        static const u32 value = u32(std::max(0L, Number("BB_FPS_LIMIT", 0)));
        return value;
    }
    bool IsCopyGpuBuffers() { static const auto value = Flag("BB_COPY_GPU_BUFFERS", false); return value; }
    bool IsDirectMemoryAccessEnabled() { static const auto value = Flag("BB_DIRECT_MEMORY_ACCESS", false); return value; }
    bool IsDumpShaders() { static const auto value = Flag("BB_DUMP_SHADERS", false); return value; }
    bool IsFsrEnabled() { static const auto value = Flag("BB_FSR1", false); return value; }
    bool IsHdrAllowed() { static const auto value = Flag("BB_HDR", false); return value; }
    bool IsNullGPU() { static const auto value = Flag("BB_NULL_GPU", false); return value; }
    bool IsPatchShaders() { return false; }
    bool IsPipelineCacheArchived() { return false; }
    bool IsPipelineCacheEnabled() { static const auto value = Flag("BB_PIPELINE_CACHE", true); return value; }
    bool IsRcasEnabled() { static const auto value = Flag("BB_RCAS", true); return value; }
    bool IsReadbackLinearImagesEnabled() { static const auto value = Flag("BB_READBACK_LINEAR", false); return value; }
    bool IsRenderdocEnabled() { return false; }
    bool IsShaderCollect() { return false; }
    bool IsUserfaultfdTracking() { return false; }
    bool IsVkCrashDiagnosticEnabled() { return false; }
    bool IsVkGuestMarkersEnabled() { static const auto value = Flag("BB_VK_MARKERS", false); return value; }
    bool IsVkHostMarkersEnabled() { static const auto value = Flag("BB_VK_MARKERS", false); return value; }
    bool IsVkValidationCoreEnabled() { return true; }
    bool IsVkValidationEnabled() { static const auto value = Flag("BB_VK_VALIDATION", false); return value; }
    bool IsVkValidationGpuEnabled() { return false; }
    bool IsVkValidationSyncEnabled() { static const auto value = Flag("BB_VK_VALIDATION_SYNC", false); return value; }
};
#define EmulatorSettings (*EmulatorSettingsImpl::GetInstance())
