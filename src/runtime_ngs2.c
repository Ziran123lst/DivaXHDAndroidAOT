/* DIVA Ngs2 audio HLE: delegates to the full shadPS4 Ngs2 DSP engine (src/ngs2_bridge.cpp). */
#include "runtime.h"

/* ARM64 Android Bionic requires PT_TLS p_align >= 64 on PIE executables. */
__thread __attribute__((aligned(64), used)) char bb_bionic_tls_align_pad;

extern uintptr_t runtime_ngs2_dsp_resolve(const char* sym);

uintptr_t runtime_ngs2_resolve(const char* name) {
    const char* sym = runtime_symbol(name);
    return sym ? runtime_ngs2_dsp_resolve(sym) : 0;
}
