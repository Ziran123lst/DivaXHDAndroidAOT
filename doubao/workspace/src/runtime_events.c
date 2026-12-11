/* HLE additions for DIVA X HD (CUSA02908): PS4 event flags and a few libkernel/
 * libScePosix imports that the Bloodborne-era runtime did not implement.
 *
 * These are wired after bbgpu_resolve(): real VideoOut/Gnm APIs provided by the
 * Vulkan backend always win; the stub here is only a fallback for --cpu-only runs
 * or for callers that appear before the GPU library registered its symbols.
 *
 * Event flags are the standard PS4 kernel synchronisation primitive. Semantics
 * follow shadPS4 / the pdxhd-aot HLE contract: OR/AND wait modes, bit-clear
 * flags and a timeout argument that is a *pointer* (NULL = infinite wait). */
#define _GNU_SOURCE
#include "runtime.h"
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ERR_BASE ((int32_t)0x80020000)
#define E_OK       0
#define E_ESRCH    ((int32_t)(ERR_BASE | 3))   /* 3: ESRCH in FreeBSD numbering */
#define E_EINVAL   ((int32_t)(ERR_BASE | 22))
#define E_ETIMEDOUT ((int32_t)(ERR_BASE | 60))

typedef struct EventFlag {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint64_t bits;
} EventFlag;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int32_t g_next_id = 0x100;

/* The id lives in a side table so the flag node stays a plain synchronisation
 * object. */
typedef struct FlagNode {
    int32_t id;
    EventFlag flag;
    struct FlagNode *next;
} FlagNode;
static FlagNode *g_nodes;

static EventFlag *flag_by_id(int32_t id) {
    for (FlagNode *n = g_nodes; n; n = n->next)
        if (n->id == id) return &n->flag;
    return NULL;
}

/* PS4 Orbis ABI:
 * int sceKernelCreateEventFlag(SceKernelEventFlag *ef, const char *pName,
 *                              uint32_t attr, uint64_t initPattern,
 *                              const SceKernelEventFlagOptParam *pOptParam);
 * Writes the 64-bit handle to *ef_out and returns 0 on success. */
static ABI int32_t ev_create_event_flag(uint64_t *ef_out, uint64_t name,
                                        uint32_t attr, uint64_t init_bits,
                                        uint64_t opt) {
    (void)name; (void)attr; (void)opt;
    if (!ef_out) return E_EINVAL;
    FlagNode *n = (FlagNode *)calloc(1, sizeof(*n));
    if (!n) return ERR_BASE | 12; /* ENOMEM */
    pthread_mutex_init(&n->flag.mu, NULL);
    pthread_cond_init(&n->flag.cv, NULL);
    n->flag.bits = init_bits;
    pthread_mutex_lock(&g_lock);
    n->id = g_next_id++;
    n->next = g_nodes;
    g_nodes = n;
    pthread_mutex_unlock(&g_lock);
    *ef_out = (uint64_t)(uint32_t)n->id;
    return E_OK;
}

/* (efId) -> error code */
static ABI int32_t ev_delete_event_flag(int32_t id) {
    pthread_mutex_lock(&g_lock);
    FlagNode **pp = &g_nodes;
    while (*pp && (*pp)->id != id) pp = &(*pp)->next;
    FlagNode *n = *pp;
    if (n) {
        *pp = n->next;
        pthread_mutex_destroy(&n->flag.mu);
        pthread_cond_destroy(&n->flag.cv);
        free(n);
    }
    pthread_mutex_unlock(&g_lock);
    return n ? E_OK : E_ESRCH;
}

/* (efId, bits) -> error code */
static ABI int32_t ev_set_event_flag(int32_t id, uint64_t bits) {
    EventFlag *f;
    pthread_mutex_lock(&g_lock);
    f = flag_by_id(id);
    pthread_mutex_unlock(&g_lock);
    if (!f) return E_ESRCH;
    pthread_mutex_lock(&f->mu);
    f->bits |= bits;
    pthread_cond_broadcast(&f->cv);
    pthread_mutex_unlock(&f->mu);
    return E_OK;
}

/* (efId, bits) -> error code */
static ABI int32_t ev_clear_event_flag(int32_t id, uint64_t bits) {
    EventFlag *f;
    pthread_mutex_lock(&g_lock);
    f = flag_by_id(id);
    pthread_mutex_unlock(&g_lock);
    if (!f) return E_ESRCH;
    pthread_mutex_lock(&f->mu);
    f->bits &= ~bits;
    pthread_mutex_unlock(&f->mu);
    return E_OK;
}

/* (ef, bits, waitMode, outBits*, timeout*) -> error code.
 * waitMode low nibble: 1=AND, 2=OR; 0x10=clear-all on match, 0x20=clear-pattern.
 * PS4 SceKernelUseconds is 32-bit unsigned (uint32_t). */
static ABI int32_t ev_wait_event_flag(uint64_t ef, uint64_t want, uint32_t mode,
                                      uint64_t *out_bits, uint32_t *timeout_usec) {
    EventFlag *f;
    pthread_mutex_lock(&g_lock);
    f = flag_by_id((int32_t)ef);
    pthread_mutex_unlock(&g_lock);
    if (!f) return E_ESRCH;
    uint32_t wm = mode & 0xf;
    if (!want || (wm != 1 && wm != 2)) return E_EINVAL;
    int is_or = (wm == 2);

    int rc = 0;
    pthread_mutex_lock(&f->mu);
    for (;;) {
        uint64_t hit = f->bits & want;
        int ready = is_or ? (hit != 0) : (hit == want);
        if (ready) break;
        if (!timeout_usec) {
            pthread_cond_wait(&f->cv, &f->mu);
            continue;
        }
        uint32_t usec = *timeout_usec;
        if (usec == 0) { rc = E_ETIMEDOUT; break; } /* poll: no wait */
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += (time_t)(usec / 1000000U);
        ts.tv_nsec += (long)(usec % 1000000U) * 1000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        if (pthread_cond_timedwait(&f->cv, &f->mu, &ts) == ETIMEDOUT) {
            uint64_t hit2 = f->bits & want;
            if (!(is_or ? hit2 != 0 : hit2 == want)) {
                *timeout_usec = 0;
                rc = E_ETIMEDOUT;
                break;
            }
        }
    }
    uint64_t result = f->bits;
    if (!rc) {
        if (mode & 0x20) f->bits &= ~want;       /* clear matched pattern */
        else if (mode & 0x10) f->bits = 0;       /* clear all */
        if (out_bits) *out_bits = result;
    }
    pthread_mutex_unlock(&f->mu);
    return rc;
}

/* (attr, guardsize) -> error code. No-op: the host pthread attr is managed by
 * runtime_thread.c; the guest only needs the call to succeed. */
static ABI int32_t ev_attr_setguardsize(uint64_t attr, uint64_t size) {
    (void)attr; (void)size;
    return 0;
}

/* DIVA X queries Pro/Neo mode to pick its high-quality asset tier. */
static ABI int32_t ev_is_neomode(void) { return 1; }

/* CPU-only fallback for sceVideoOutOpen: hand out a stable handle so the game's
 * renderer init advances. This resolver runs after bbgpu_resolve(), so in GPU
 * mode the real VideoOut/Gnm backend always answers first. */
static ABI int32_t ev_video_out_open(uint64_t user_id, int32_t bus_type,
                                     int32_t pixel_format, uint64_t reserved) {
    (void)user_id; (void)bus_type; (void)pixel_format; (void)reserved;
    return 1; /* first video-out handle */
}

/* sceVideoOutGetResolutionStatus(handle, SceVideoOutResolutionStatus*):
 * CPU-only fallback reporting 1920x1080 @ 59.94Hz (48-byte Orbis struct). */
static ABI int32_t ev_get_resolution_status(uint64_t handle, void *out) {
    (void)handle;
    if (out) {
        struct {
            uint32_t full_width, full_height, pane_width, pane_height;
            uint64_t refresh_rate;
            float inches;
            uint16_t flags, reserved0;
            uint32_t reserved1[4];
        } st;
        memset(&st, 0, sizeof(st));
        st.full_width = 1920;
        st.full_height = 1080;
        st.pane_width = 1920;
        st.pane_height = 1080;
        st.refresh_rate = 3; /* 59.94 Hz */
        st.inches = 50.0f;
        memcpy(out, &st, sizeof(st));
    }
    return 0;
}

/* sceVrTrackerQueryMemory(void* out, ...): VR is unused by DIVA X rhythm play. */
static ABI int32_t ev_vr_query_memory(void *out) {
    if (out) memset(out, 0, 0x20);
    return 0;
}

/* Recorder-style placeholder for semantic-unknown imports: return 0. */
static ABI int32_t ev_noop(void) { return 0; }

static const RuntimeExport exports[] = {
    {"sceKernelCreateEventFlag", (void *)ev_create_event_flag},
    {"sceKernelDeleteEventFlag", (void *)ev_delete_event_flag},
    {"sceKernelSetEventFlag", (void *)ev_set_event_flag},
    {"sceKernelClearEventFlag", (void *)ev_clear_event_flag},
    {"sceKernelWaitEventFlag", (void *)ev_wait_event_flag},
    {"posix_pthread_attr_setguardsize", (void *)ev_attr_setguardsize},
    {"sceKernelIsNeoMode", (void *)ev_is_neomode},
    {"sceVideoOutOpen", (void *)ev_video_out_open},
};

/* DIVA X HD (CUSA02908) imports whose names are missing from the diagnostic
 * table, or whose shadPS4 name has no existing HLE export. Matched by NID stem
 * because the "#x#y" library signature varies by firmware. */
typedef struct { const char *nid; void *fn; } NidStub;
static const NidStub nid_stubs[] = {
    {"6kPnj51T62Y", (void *)ev_get_resolution_status}, /* sceVideoOutGetResolutionStatus */
    {"K7yhYrsIBPc", (void *)ev_vr_query_memory},       /* sceVrTrackerQueryMemory */
    {"El+cQ20DynU", (void *)ev_noop},                  /* libkernel, unknown */
    {"s-J66ar9g50", (void *)ev_noop},                  /* libSceHmd, unknown */
    {"z-RMILqP6tE", (void *)ev_noop},                  /* libSceHmd, unknown */
};

uintptr_t runtime_events_resolve(const char *name) {
    uintptr_t v = runtime_lookup(exports, sizeof(exports) / sizeof(*exports), name);
    if (v) return v;
    /* Fall back to a raw NID stem match for the entries above. */
    const char *hash = strchr(name, '#');
    size_t stem = hash ? (size_t)(hash - name) : strlen(name);
    for (size_t i = 0; i < sizeof(nid_stubs) / sizeof(*nid_stubs); ++i) {
        const char *n = nid_stubs[i].nid;
        if (strlen(n) == stem && !strncmp(n, name, stem))
            return (uintptr_t)nid_stubs[i].fn;
    }
    return 0;
}
