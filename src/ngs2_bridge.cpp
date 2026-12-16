// Real libSceNgs2 DSP bridge for DIVA/FTDX Android AOT runtime.
// Replaces the 45-line silence stub in runtime_ngs2.c with shadPS4's full Ngs2 DSP engine.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <atomic>

#include "core/libraries/ngs2/ngs2.h"
#include "core/libraries/ngs2/ngs2_impl.h"

namespace Libraries::Ngs2 {
// Defined in ngs2.cpp but not linked into the probe; provide a minimal local
// implementation below so BGM parsing no longer falls through to a no-op STUB.
s32 PS4_SYSV_ABI sceNgs2ParseWaveformData(const void* data, size_t dataSize,
                                          OrbisNgs2WaveformInfo* outInfo);
} // namespace Libraries::Ngs2

namespace {

using namespace Libraries::Ngs2;

std::atomic<uint64_t> g_render_calls{0};
std::atomic<uint64_t> g_render_nonzero{0};
std::atomic<uint64_t> g_voice_ctrl_calls{0};
std::atomic<uint64_t> g_voice_ctrl_errs{0};

s32 PS4_SYSV_ABI wrap_SystemCreate(const OrbisNgs2SystemOption* option,
                                   const OrbisNgs2ContextBufferInfo* bufferInfo,
                                   OrbisNgs2Handle* outHandle) {
    s32 r = Impl::SystemCreate(option, bufferInfo, outHandle);
    std::printf("Ngs2: SystemCreate(sr=%u, grain=%u, maxGrain=%u) -> 0x%x handle=%#llx\n",
                option ? option->sampleRate : 0, option ? option->numGrainSamples : 0,
                option ? option->maxGrainSamples : 0, (unsigned)r,
                (unsigned long long)(outHandle ? *outHandle : 0));
    std::fflush(stdout);
    return r;
}

s32 PS4_SYSV_ABI wrap_SystemDestroy(OrbisNgs2Handle h, OrbisNgs2ContextBufferInfo* out) {
    return Impl::SystemDestroy(h, out);
}

s32 PS4_SYSV_ABI wrap_SystemQueryBufferSize(const OrbisNgs2SystemOption* option,
                                            OrbisNgs2ContextBufferInfo* out) {
    s32 r = Impl::SystemQueryBufferSize(option, out);
    std::printf("Ngs2: SystemQueryBufferSize -> 0x%x size=%zu\n",
                (unsigned)r, out ? out->hostBufferSize : 0);
    return r;
}

s32 PS4_SYSV_ABI wrap_SystemRender(OrbisNgs2Handle h, const OrbisNgs2RenderBufferInfo* bufs,
                                   u32 n) {
    s32 r = Impl::SystemRender(h, bufs, n);
    uint64_t c = g_render_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (r == 0 && bufs && n > 0 && bufs[0].buffer && bufs[0].bufferSize > 0) {
        const uint8_t* p = static_cast<const uint8_t*>(bufs[0].buffer);
        size_t sz = bufs[0].bufferSize;
        bool nz = false;
        for (size_t i = 0; i < sz; i += 4) {
            if (p[i] || (i + 1 < sz && p[i + 1])) { nz = true; break; }
        }
        if (nz) {
            uint64_t nzc = g_render_nonzero.fetch_add(1, std::memory_order_relaxed) + 1;
            if (nzc == 1 || nzc == 100 || (nzc % 1000) == 0) {
                std::printf("Ngs2: SystemRender ACTIVE non-silent #%llu (total=%llu, n=%u, wf=0x%x, ch=%u, sz=%zu)\n",
                            (unsigned long long)nzc, (unsigned long long)c, n,
                            bufs[0].waveformType, bufs[0].numChannels, sz);
                std::fflush(stdout);
            }
        }
        if (n >= 2 && bufs[1].buffer && bufs[1].bufferSize > 0) {
            const uint8_t* p1 = static_cast<const uint8_t*>(bufs[1].buffer);
            size_t sz1 = bufs[1].bufferSize;
            bool nz1 = false;
            for (size_t i = 0; i < sz1; i += 4) {
                if (p1[i] || (i + 1 < sz1 && p1[i + 1])) { nz1 = true; break; }
            }
            if (nz1) {
                static std::atomic<uint64_t> nz1c{0};
                uint64_t k = nz1c.fetch_add(1, std::memory_order_relaxed) + 1;
                if (k == 1 || (k % 1000) == 0) {
                    std::printf("Ngs2: SystemRender BUF[1] non-silent #%llu (total=%llu, wf=0x%x, ch=%u, sz=%zu)\n",
                                (unsigned long long)k, (unsigned long long)c,
                                bufs[1].waveformType, bufs[1].numChannels, sz1);
                    std::fflush(stdout);
                }
            }
        }
    }
    if (c == 1 || c == 500) {
        std::printf("Ngs2: SystemRender #%llu r=0x%x n=%u wf=0x%x ch=%u sz=%zu nonzero=%llu ctrl=%llu errs=%llu\n",
                    (unsigned long long)c, (unsigned)r, n,
                    (bufs && n) ? bufs[0].waveformType : 0,
                    (bufs && n) ? bufs[0].numChannels : 0,
                    (bufs && n) ? bufs[0].bufferSize : 0,
                    (unsigned long long)g_render_nonzero.load(std::memory_order_relaxed),
                    (unsigned long long)g_voice_ctrl_calls.load(std::memory_order_relaxed),
                    (unsigned long long)g_voice_ctrl_errs.load(std::memory_order_relaxed));
        std::fflush(stdout);
    }
    return r;
}

s32 PS4_SYSV_ABI wrap_RackCreate(OrbisNgs2Handle sys, u32 rackId, const OrbisNgs2RackOption* option,
                                 const OrbisNgs2ContextBufferInfo* bi, OrbisNgs2Handle* out) {
    s32 r = Impl::RackCreate(sys, rackId, option, bi, out);
    std::printf("Ngs2: RackCreate(rackId=0x%x, maxVoices=%u, maxPorts=%u) -> 0x%x handle=%#llx\n",
                rackId, option ? option->maxVoices : 0, option ? option->maxPorts : 0,
                (unsigned)r, (unsigned long long)(out ? *out : 0));
    std::fflush(stdout);
    return r;
}

s32 PS4_SYSV_ABI wrap_RackDestroy(OrbisNgs2Handle h, OrbisNgs2ContextBufferInfo* out) {
    return Impl::RackDestroy(h, out);
}

s32 PS4_SYSV_ABI wrap_RackQueryBufferSize(u32 rackId, const OrbisNgs2RackOption* option,
                                          OrbisNgs2ContextBufferInfo* out) {
    s32 r = Impl::RackQueryBufferSize(rackId, option, out);
    std::printf("Ngs2: RackQueryBufferSize(rackId=0x%x) -> 0x%x size=%zu\n",
                rackId, (unsigned)r, out ? out->hostBufferSize : 0);
    return r;
}

s32 PS4_SYSV_ABI wrap_RackGetVoiceHandle(OrbisNgs2Handle rack, u32 idx, OrbisNgs2Handle* out) {
    return Impl::RackGetVoiceHandle(rack, idx, out);
}

s32 PS4_SYSV_ABI wrap_VoiceControl(OrbisNgs2Handle voice, const OrbisNgs2VoiceParamHeader* paramList) {
    g_voice_ctrl_calls.fetch_add(1, std::memory_order_relaxed);
    s32 r = Impl::VoiceControl(voice, paramList);
    if (r < 0) {
        uint64_t ec = g_voice_ctrl_errs.fetch_add(1, std::memory_order_relaxed) + 1;
        if (ec <= 32) {
            u32 pid = paramList ? paramList->id : 0;
            u16 psz = paramList ? paramList->size : 0;
            std::printf("Ngs2: VoiceControl ERR #%llu -> 0x%x (paramId=0x%x size=%u)\n",
                        (unsigned long long)ec, (unsigned)r, pid, (unsigned)psz);
            std::fflush(stdout);
        }
    }
    return r;
}

s32 PS4_SYSV_ABI wrap_VoiceGetState(OrbisNgs2Handle voice, OrbisNgs2VoiceState* out, size_t sz) {
    return Impl::VoiceGetState(voice, out, sz);
}

s32 PS4_SYSV_ABI wrap_VoiceGetStateFlags(OrbisNgs2Handle voice, u32* out) {
    return Impl::VoiceGetStateFlags(voice, out);
}

s32 PS4_SYSV_ABI wrap_ParseWaveformData(const void* data, size_t dataSize,
                                         OrbisNgs2WaveformInfo* outInfo) {
    if (!outInfo) {
        return -1;
    }
    std::memset(outInfo, 0, sizeof(*outInfo));
    const auto* b = static_cast<const unsigned char*>(data);
    if (!data || dataSize < 0x30 || std::memcmp(b, "VAGp", 4) != 0) {
        // Unknown codec (the first parsed blob is a text file, not audio).
        return 0;
    }
    // DIVA X HD VAGp header: +0x0c data bytes, +0x10 sample rate, +0x1c channels,
    // +0x20 sample count. The DSP consumes one block covering the whole payload.
    // VAGp header fields are big-endian in this dump.
    auto rd32be = [&](size_t off) -> u32 {
        return ((u32)b[off] << 24) | ((u32)b[off + 1] << 16) |
               ((u32)b[off + 2] << 8) | (u32)b[off + 3];
    };
    const u32 payload = rd32be(0x0c);
    const u32 rate = rd32be(0x10);
    // Standard PS4/DIVA VAGp header stores channel count at +0x1e (0x01=mono, 0x02=stereo,
    // 16-byte unit interleaved per channel); fall back to +0x1d or 1 if zero.
    const u32 ch = b[0x1e] ? b[0x1e] : (b[0x1d] ? b[0x1d] : 1u);
    const u32 samples = rd32be(0x20);
    const u32 dataSz = payload ? payload : (u32)(dataSize - 0x30);
    const u32 unitBytes = 16u * ch;
    const u32 totalSamples = samples ? samples : ((dataSz / unitBytes) * 28u);
    static std::atomic<u32> printed{0};
    if (printed.fetch_add(1) < 8) {
        std::printf("Ngs2: VAGp parsed rate=%u ch=%u samples=%u payload=%u total=%zu\n",
                    rate, ch, totalSamples, dataSz, dataSize);
        std::fflush(stdout);
    }
    outInfo->format.waveformType = 0x1c; // VAG
    outInfo->format.numChannels = ch;
    outInfo->format.sampleRate = rate ? rate : 44100;
    outInfo->format.configData = 1; // 1 ADPCM unit (16 bytes) interleave per channel
    outInfo->dataOffset = 0x30;
    outInfo->dataSize = dataSz;
    outInfo->numSamples = totalSamples;
    outInfo->audioUnitSize = unitBytes;
    outInfo->numAudioUnitSamples = 28;
    outInfo->numAudioUnitPerFrame = 1;
    outInfo->audioFrameSize = unitBytes;
    outInfo->numAudioFrameSamples = 28;
    outInfo->numBlocks = 1;
    outInfo->aBlock[0].dataOffset = 0x30;
    outInfo->aBlock[0].dataSize = outInfo->dataSize;
    outInfo->aBlock[0].numRepeats = 0;
    outInfo->aBlock[0].numSkipSamples = 0;
    outInfo->aBlock[0].numSamples = samples;
    outInfo->aBlock[0].userData = 0;
    return 0;
}

struct Ngs2Export {
    const char* name;
    uintptr_t fn;
};

static const Ngs2Export kExports[] = {
    // DIVA X HD imports the allocator variants and the waveform parser. Without
    // these entries runtime_ngs2_resolve() returns 0 and the import falls through
    // to the no-op STUB, leaving the BGM voice permanently "playing" (movie state
    // 3 never advances). Route them to the real Impl/SDK entry points.
    {"sceNgs2SystemCreateWithAllocator", reinterpret_cast<uintptr_t>(&Impl::SystemCreateWithAllocator)},
    {"sceNgs2RackCreateWithAllocator", reinterpret_cast<uintptr_t>(&Impl::RackCreateWithAllocator)},
    {"sceNgs2ParseWaveformData", reinterpret_cast<uintptr_t>(&wrap_ParseWaveformData)},
    {"sceNgs2SystemCreate", reinterpret_cast<uintptr_t>(&wrap_SystemCreate)},
    {"sceNgs2SystemDestroy", reinterpret_cast<uintptr_t>(&wrap_SystemDestroy)},
    {"sceNgs2SystemQueryBufferSize", reinterpret_cast<uintptr_t>(&wrap_SystemQueryBufferSize)},
    {"sceNgs2SystemRender", reinterpret_cast<uintptr_t>(&wrap_SystemRender)},
    {"sceNgs2SystemGetInfo", reinterpret_cast<uintptr_t>(&Impl::SystemGetInfo)},
    {"sceNgs2SystemGetUserData", reinterpret_cast<uintptr_t>(&Impl::SystemGetUserData)},
    {"sceNgs2SystemSetUserData", reinterpret_cast<uintptr_t>(&Impl::SystemSetUserData)},
    {"sceNgs2SystemSetGrainSamples", reinterpret_cast<uintptr_t>(&Impl::SystemSetGrainSamples)},
    {"sceNgs2SystemSetSampleRate", reinterpret_cast<uintptr_t>(&Impl::SystemSetSampleRate)},
    {"sceNgs2SystemEnumHandles", reinterpret_cast<uintptr_t>(&Impl::SystemEnumHandles)},
    {"sceNgs2SystemEnumRackHandles", reinterpret_cast<uintptr_t>(&Impl::SystemEnumRackHandles)},
    {"sceNgs2RackCreate", reinterpret_cast<uintptr_t>(&wrap_RackCreate)},
    {"sceNgs2RackDestroy", reinterpret_cast<uintptr_t>(&wrap_RackDestroy)},
    {"sceNgs2RackQueryBufferSize", reinterpret_cast<uintptr_t>(&wrap_RackQueryBufferSize)},
    {"sceNgs2RackGetVoiceHandle", reinterpret_cast<uintptr_t>(&wrap_RackGetVoiceHandle)},
    {"sceNgs2RackGetInfo", reinterpret_cast<uintptr_t>(&Impl::RackGetInfo)},
    {"sceNgs2RackGetUserData", reinterpret_cast<uintptr_t>(&Impl::RackGetUserData)},
    {"sceNgs2RackSetUserData", reinterpret_cast<uintptr_t>(&Impl::RackSetUserData)},
    {"sceNgs2VoiceControl", reinterpret_cast<uintptr_t>(&wrap_VoiceControl)},
    {"sceNgs2VoiceGetOwner", reinterpret_cast<uintptr_t>(&Impl::VoiceGetOwner)},
    {"sceNgs2VoiceGetState", reinterpret_cast<uintptr_t>(&wrap_VoiceGetState)},
    {"sceNgs2VoiceGetStateFlags", reinterpret_cast<uintptr_t>(&wrap_VoiceGetStateFlags)},
};

} // namespace

extern "C" uintptr_t runtime_ngs2_dsp_resolve(const char* name) {
    if (!name) return 0;
    for (const auto& e : kExports) {
        if (std::strcmp(e.name, name) == 0) {
            return e.fn;
        }
    }
    return 0;
}
