/* libSceVideodec2 HLE for DIVA X HD (CUSA02908) raw .avc movie playback.
 *
 * Unlike FTDX (CUSA08053), which uses libSceAvPlayer, DIVA X HD decodes
 * rom/movie/opening.avc via libSceVideodec2. When libSceVideodec2 was left as
 * zero-returning stubs, sceVideodec2QueryComputeMemoryInfo left cpuMemorySize
 * at 0, causing sceKernelAllocateDirectMemory(len=0) to fail with EINVAL; the
 * movie decoder entered error state (6) while seqOpening's Movie::IsPrepared()
 * polls forever for state == 3 before calling white_out or polling skip input,
 * stalling permanently on the post-CRYPTON white screen.
 *
 * This module implements the full 10-function libSceVideodec2 lifecycle with
 * valid memory queries, black NV12 frame output, and attachedData ring-slot
 * echo so seqOpening prepares cleanly, calls white_out, accepts cross/options
 * skip, and advances to seqTitle. */
#define _GNU_SOURCE /* syscall(SYS_gettid) in the CreateDecoder log */
#include "runtime.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>

typedef struct {
    uint64_t this_size;
    uint64_t cpu_memory_size;
    void    *cpu_memory;
} Videodec2ComputeMemoryInfo;

typedef struct {
    uint64_t this_size;
    uint32_t codec_type;
    uint32_t profile;
    uint32_t max_level;
    int32_t  max_dpb_frame_count;
    uint32_t max_frame_width;
    uint32_t max_frame_height;
    uint32_t reserved0;
    uint32_t decode_pipeline_depth;
    void    *compute_queue;
} Videodec2DecoderConfigInfo;

typedef struct {
    uint64_t this_size;
    uint64_t cpu_memory_size;
    void    *cpu_memory;
    uint64_t gpu_memory_size;
    void    *gpu_memory;
    uint64_t cpu_gpu_memory_size;
    void    *cpu_gpu_memory;
    uint64_t max_frame_buffer_size;
    uint32_t frame_buffer_alignment;
    uint32_t reserved;
} Videodec2DecoderMemoryInfo;

typedef struct {
    uint64_t    this_size;
    const void *au_data;
    uint64_t    au_size;
    uint64_t    pts_data;
    uint64_t    dts_data;
    uint64_t    attached_data;
} Videodec2InputData;

typedef struct {
    uint64_t this_size;
    void    *frame_buffer;
    uint64_t frame_buffer_size;
    uint8_t  is_accepted;
    uint8_t  reserved[7];
} Videodec2FrameBuffer;

typedef struct {
    uint64_t this_size;
    uint8_t  is_valid;
    uint8_t  is_error_frame;
    uint8_t  picture_count;
    uint8_t  reserved0;
    uint32_t codec_type;
    uint32_t frame_pitch;
    uint32_t frame_width;
    uint32_t frame_height;
    uint32_t reserved1;
    uint64_t internal_attached;
    uint64_t internal_pts;
} Videodec2OutputInfo;

typedef struct {
    uint64_t this_size;
    uint8_t  is_valid;
    uint8_t  reserved0[3];
    uint32_t codec_type;
    uint64_t pts_data;
    uint64_t dts_data;
    uint64_t attached_data;
    uint32_t frame_width;
    uint32_t frame_height;
    uint32_t frame_pitch;
    uint32_t crop_left;
    uint32_t crop_right;
    uint32_t crop_top;
    uint32_t crop_bottom;
    uint8_t  reserved1[0x24];
} Videodec2PictureInfo;

typedef struct {
    uint32_t codec_type;
    uint32_t width;
    uint32_t height;
    uint64_t frame_index;
} Videodec2DecoderState;

/* BB_VD2_MAX_FRAMES=<n>: report end-of-stream after n decoded frames (0 = never, the default).
 * The port cannot decode AVC (black NV12 frames) and seqOpening paces the movie by frames: a
 * whole opening.avc at the port's software-rendered frame rate keeps the title away for tens of
 * minutes. A small limit ends the movie the way a real end of stream does (sceVideodec2Decode
 * reports no picture, sceVideodec2Flush returns none), so seqOpening advances to seqTitle. */
static uint32_t vd2_max_frames(void) {
    static int value = -1;
    if (value < 0) {
        const char *env = getenv("BB_VD2_MAX_FRAMES");
        value = env ? atoi(env) : 0;
        if (value < 0) value = 0;
    }
    return (uint32_t)value;
}

static uint64_t align_up_u64(uint64_t v, uint64_t align) {
    return (v + align - 1) & ~(align - 1);
}

static ABI int32_t vd2_query_compute_memory_info(Videodec2ComputeMemoryInfo *info) {
    fprintf(stderr, "Runtime: sceVideodec2QueryComputeMemoryInfo (info=%p)\n", (void*)info);
    if (!info) return (int32_t)0x811d0001u;
    info->cpu_memory_size = 0x40000u; /* 256 KiB, 16 KiB aligned */
    return 0;
}

static ABI int32_t vd2_allocate_compute_queue(const void *cfg, const void *mem, void **queue) {
    (void)cfg;
    (void)mem;
    if (!queue) return (int32_t)0x811d0001u;
    *queue = (void *)(uintptr_t)0x56444351u; /* non-null sentinel handle */
    return 0;
}

static ABI int32_t vd2_release_compute_queue(void *queue) {
    (void)queue;
    return 0;
}

static ABI int32_t vd2_query_decoder_memory_info(const Videodec2DecoderConfigInfo *cfg,
                                                 Videodec2DecoderMemoryInfo *mem) {
    if (!mem) return (int32_t)0x811d0001u;
    uint32_t w = (cfg && cfg->max_frame_width) ? cfg->max_frame_width : 1920u;
    uint32_t h = (cfg && cfg->max_frame_height) ? cfg->max_frame_height : 1088u;
    uint64_t nv12_size = (uint64_t)w * (uint64_t)h * 3u / 2u;
    mem->cpu_memory_size = 0x10000u;   /* 64 KiB heap */
    mem->gpu_memory_size = 0x200000u;  /* 2 MiB DirectMemory (2 MiB aligned) */
    mem->cpu_gpu_memory_size = 0x200000u;
    mem->max_frame_buffer_size = align_up_u64(nv12_size, 0x4000u);
    mem->frame_buffer_alignment = 0x4000u;
    return 0;
}

static ABI int32_t vd2_create_decoder(const Videodec2DecoderConfigInfo *cfg,
                                      const Videodec2DecoderMemoryInfo *mem,
                                      void **decoder) {
    (void)mem;
    if (!decoder) return (int32_t)0x811d0001u;
    Videodec2DecoderState *st = (Videodec2DecoderState *)calloc(1, sizeof(*st));
    if (!st) return (int32_t)0x811d0002u;
    st->codec_type = (cfg && cfg->codec_type) ? cfg->codec_type : 1u;
    st->width = (cfg && cfg->max_frame_width) ? cfg->max_frame_width : 1920u;
    st->height = (cfg && cfg->max_frame_height) ? cfg->max_frame_height : 1088u;
    *decoder = st;
    fprintf(stderr, "Runtime: sceVideodec2CreateDecoder -> %ux%u (black-frame HLE) tid=%ld\n",
            st->width, st->height, (long)syscall(SYS_gettid));
    return 0;
}

static ABI int32_t vd2_delete_decoder(void *decoder) {
    free(decoder);
    return 0;
}

static ABI int32_t vd2_reset(void *decoder) {
    Videodec2DecoderState *st = (Videodec2DecoderState *)decoder;
    if (st) st->frame_index = 0;
    return 0;
}

static ABI int32_t vd2_decode(void *decoder, const Videodec2InputData *in,
                              const Videodec2FrameBuffer *fb, Videodec2OutputInfo *out) {
    Videodec2DecoderState *st = (Videodec2DecoderState *)decoder;
    uint32_t w = (st && st->width) ? st->width : 1920u;
    uint32_t h = (st && st->height) ? st->height : 1088u;
    if (st) st->frame_index++;

    /* Past the configured length: no picture, exactly like the last packet of a real stream. */
    const uint32_t max_frames = vd2_max_frames();
    if (max_frames != 0 && st && st->frame_index > max_frames) {
        if (out) {
            uint64_t saved_size = out->this_size;
            memset(out, 0, sizeof(*out));
            out->this_size = saved_size ? saved_size : sizeof(*out);
            out->is_valid = 0;
            out->picture_count = 0;
        }
        return 0;
    }

    /* Fill NV12 buffer with neutral black (Y=0x10, UV=0x80) so YUV->RGB does
     * not show bright green garbage while skipping or playing opening.avc. */
    if (fb && fb->frame_buffer && fb->frame_buffer_size > 0) {
        uint64_t y_bytes = (uint64_t)w * (uint64_t)h;
        uint64_t uv_bytes = y_bytes / 2u;
        if (y_bytes + uv_bytes <= fb->frame_buffer_size) {
            uint8_t *p = (uint8_t *)fb->frame_buffer;
            memset(p, 0x10, (size_t)y_bytes);
            memset(p + y_bytes, 0x80, (size_t)uv_bytes);
        }
    }

    if (out) {
        uint64_t saved_size = out->this_size;
        memset(out, 0, sizeof(*out));
        out->this_size = saved_size ? saved_size : sizeof(*out);
        out->is_valid = 1;
        out->is_error_frame = 0;
        out->picture_count = 1;
        out->codec_type = st ? st->codec_type : 1u;
        out->frame_pitch = w;
        out->frame_width = w;
        out->frame_height = h;
        out->internal_attached = in ? in->attached_data : 0;
        uint64_t pts = (in && in->pts_data != 0) ? in->pts_data : (st ? st->frame_index : 1u);
        out->internal_pts = pts ? pts : 1u;
    }
    return 0;
}

static ABI int32_t vd2_flush(void *decoder, const Videodec2FrameBuffer *fb,
                             Videodec2OutputInfo *out) {
    (void)decoder;
    (void)fb;
    if (out) {
        uint64_t saved_size = out->this_size;
        memset(out, 0, sizeof(*out));
        out->this_size = saved_size ? saved_size : sizeof(*out);
        out->is_valid = 0;
        out->picture_count = 0;
    }
    return 0;
}

static ABI int32_t vd2_get_picture_info(const Videodec2OutputInfo *out,
                                        Videodec2PictureInfo *pic, void *avc_info) {
    (void)avc_info;
    if (!pic) return (int32_t)0x811d0001u;
    uint64_t saved_size = pic->this_size;
    memset(pic, 0, sizeof(*pic));
    pic->this_size = saved_size ? saved_size : sizeof(*pic);
    if (out && out->is_valid) {
        pic->is_valid = 1;
        pic->codec_type = out->codec_type ? out->codec_type : 1u;
        pic->pts_data = out->internal_pts ? out->internal_pts : 1u;
        pic->dts_data = pic->pts_data;
        pic->attached_data = out->internal_attached;
        pic->frame_width = out->frame_width ? out->frame_width : 1920u;
        pic->frame_height = out->frame_height ? out->frame_height : 1088u;
        pic->frame_pitch = out->frame_pitch ? out->frame_pitch : pic->frame_width;
    }
    return 0;
}

static const RuntimeExport exports[] = {
    {"sceVideodec2QueryComputeMemoryInfo", (void *)vd2_query_compute_memory_info},
    {"sceVideodec2AllocateComputeQueue",   (void *)vd2_allocate_compute_queue},
    {"sceVideodec2ReleaseComputeQueue",    (void *)vd2_release_compute_queue},
    {"sceVideodec2QueryDecoderMemoryInfo", (void *)vd2_query_decoder_memory_info},
    {"sceVideodec2CreateDecoder",          (void *)vd2_create_decoder},
    {"sceVideodec2DeleteDecoder",          (void *)vd2_delete_decoder},
    {"sceVideodec2Reset",                  (void *)vd2_reset},
    {"sceVideodec2Decode",                 (void *)vd2_decode},
    {"sceVideodec2Flush",                  (void *)vd2_flush},
    {"sceVideodec2GetPictureInfo",         (void *)vd2_get_picture_info},
};

uintptr_t runtime_videodec2_resolve(const char *name) {
    uintptr_t fn = RUNTIME_LOOKUP(exports, name);
    if (fn) fprintf(stderr, "Runtime: videodec2 bound %s\n", name);
    return fn;
}
