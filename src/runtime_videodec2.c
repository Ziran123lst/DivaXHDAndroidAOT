/* libSceVideodec2 HLE for DIVA X HD (CUSA02908) raw .avc movie playback.
 *
 * Uses Android NDK AMediaCodec (hardware H.264 -> NV12) on Android so opening.avc
 * and in-game movies decode in hardware on Snapdragon/Adreno, with automatic
 * fallback to neutral black NV12 frames if the codec is unavailable or priming. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#ifdef __ANDROID__
#include <dlfcn.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

static struct {
    int loaded;
    AMediaCodec* (*createDecoderByType)(const char*);
    media_status_t (*configure)(AMediaCodec*, const AMediaFormat*, ANativeWindow*, AMediaCrypto*, uint32_t);
    media_status_t (*start)(AMediaCodec*);
    media_status_t (*stop)(AMediaCodec*);
    media_status_t (*flush)(AMediaCodec*);
    media_status_t (*deleteCodec)(AMediaCodec*);
    ssize_t (*dequeueInputBuffer)(AMediaCodec*, int64_t);
    uint8_t* (*getInputBuffer)(AMediaCodec*, size_t, size_t*);
    media_status_t (*queueInputBuffer)(AMediaCodec*, size_t, off_t, size_t, uint64_t, uint32_t);
    ssize_t (*dequeueOutputBuffer)(AMediaCodec*, AMediaCodecBufferInfo*, int64_t);
    uint8_t* (*getOutputBuffer)(AMediaCodec*, size_t, size_t*);
    media_status_t (*releaseOutputBuffer)(AMediaCodec*, size_t, bool);
    AMediaFormat* (*getOutputFormat)(AMediaCodec*);
    AMediaFormat* (*formatNew)(void);
    media_status_t (*formatDelete)(AMediaFormat*);
    void (*formatSetString)(AMediaFormat*, const char*, const char*);
    void (*formatSetInt32)(AMediaFormat*, const char*, int32_t);
    bool (*formatGetInt32)(AMediaFormat*, const char*, int32_t*);
} mc;

static int mc_load(void) {
    if (mc.loaded) return mc.loaded > 0;
    void *h = dlopen("libmediandk.so", RTLD_NOW);
    if (!h) { mc.loaded = -1; return 0; }
    mc.createDecoderByType = dlsym(h, "AMediaCodec_createDecoderByType");
    mc.configure = dlsym(h, "AMediaCodec_configure");
    mc.start = dlsym(h, "AMediaCodec_start");
    mc.stop = dlsym(h, "AMediaCodec_stop");
    mc.flush = dlsym(h, "AMediaCodec_flush");
    mc.deleteCodec = dlsym(h, "AMediaCodec_delete");
    mc.dequeueInputBuffer = dlsym(h, "AMediaCodec_dequeueInputBuffer");
    mc.getInputBuffer = dlsym(h, "AMediaCodec_getInputBuffer");
    mc.queueInputBuffer = dlsym(h, "AMediaCodec_queueInputBuffer");
    mc.dequeueOutputBuffer = dlsym(h, "AMediaCodec_dequeueOutputBuffer");
    mc.getOutputBuffer = dlsym(h, "AMediaCodec_getOutputBuffer");
    mc.releaseOutputBuffer = dlsym(h, "AMediaCodec_releaseOutputBuffer");
    mc.getOutputFormat = dlsym(h, "AMediaCodec_getOutputFormat");
    mc.formatNew = dlsym(h, "AMediaFormat_new");
    mc.formatDelete = dlsym(h, "AMediaFormat_delete");
    mc.formatSetString = dlsym(h, "AMediaFormat_setString");
    mc.formatSetInt32 = dlsym(h, "AMediaFormat_setInt32");
    mc.formatGetInt32 = dlsym(h, "AMediaFormat_getInt32");
    mc.loaded = (mc.createDecoderByType && mc.configure && mc.start && mc.stop && mc.flush &&
                 mc.deleteCodec && mc.dequeueInputBuffer && mc.getInputBuffer && mc.queueInputBuffer &&
                 mc.dequeueOutputBuffer && mc.getOutputBuffer && mc.releaseOutputBuffer &&
                 mc.getOutputFormat && mc.formatNew && mc.formatDelete &&
                 mc.formatSetString && mc.formatSetInt32 && mc.formatGetInt32) ? 1 : -1;
    return mc.loaded > 0;
}
#endif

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
#ifdef __ANDROID__
    AMediaCodec *codec;
    int32_t out_w;
    int32_t out_h;
    int32_t out_stride;
    int32_t out_slice_h;
    int32_t out_color_fmt;
    uint64_t decoded_frames;
#endif
} Videodec2DecoderState;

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
    *queue = (void *)(uintptr_t)0x56444351u;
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
    mem->cpu_memory_size = 0x10000u;
    mem->gpu_memory_size = 0x200000u;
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
#ifdef __ANDROID__
    st->out_w = (int32_t)st->width;
    st->out_h = (int32_t)st->height;
    st->out_stride = (int32_t)st->width;
    st->out_slice_h = (int32_t)st->height;
    if (mc_load()) {
        AMediaCodec *codec = mc.createDecoderByType("video/avc");
        if (codec) {
            AMediaFormat *fmt = mc.formatNew();
            mc.formatSetString(fmt, "mime", "video/avc");
            mc.formatSetInt32(fmt, "width", (int32_t)st->width);
            mc.formatSetInt32(fmt, "height", (int32_t)st->height);
            mc.formatSetInt32(fmt, "color-format", 21); /* COLOR_FormatYUV420SemiPlanar (NV12) */
            media_status_t cr = mc.configure(codec, fmt, NULL, NULL, 0);
            mc.formatDelete(fmt);
            if (cr == AMEDIA_OK && mc.start(codec) == AMEDIA_OK) {
                st->codec = codec;
            } else {
                fprintf(stderr, "Runtime: AMediaCodec configure/start failed (%d), falling back to black-frame\n", (int)cr);
                mc.deleteCodec(codec);
            }
        }
    }
    fprintf(stderr, "Runtime: sceVideodec2CreateDecoder -> %ux%u (%s) tid=%ld\n",
            st->width, st->height, st->codec ? "AMediaCodec HW H.264" : "black-frame fallback",
            (long)syscall(SYS_gettid));
#else
    fprintf(stderr, "Runtime: sceVideodec2CreateDecoder -> %ux%u (black-frame HLE) tid=%ld\n",
            st->width, st->height, (long)syscall(SYS_gettid));
#endif
    *decoder = st;
    return 0;
}

static ABI int32_t vd2_delete_decoder(void *decoder) {
    Videodec2DecoderState *st = (Videodec2DecoderState *)decoder;
    if (st) {
#ifdef __ANDROID__
        if (st->codec) {
            mc.stop(st->codec);
            mc.deleteCodec(st->codec);
            st->codec = NULL;
        }
#endif
        free(st);
    }
    return 0;
}

static ABI int32_t vd2_reset(void *decoder) {
    Videodec2DecoderState *st = (Videodec2DecoderState *)decoder;
    if (st) {
        st->frame_index = 0;
#ifdef __ANDROID__
        if (st->codec) mc.flush(st->codec);
#endif
    }
    return 0;
}

static ABI int32_t vd2_decode(void *decoder, const Videodec2InputData *in,
                              const Videodec2FrameBuffer *fb, Videodec2OutputInfo *out) {
    Videodec2DecoderState *st = (Videodec2DecoderState *)decoder;
    uint32_t w = (st && st->width) ? st->width : 1920u;
    uint32_t h = (st && st->height) ? st->height : 1088u;
    if (st) st->frame_index++;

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

    int decoded_ok = 0;
#ifdef __ANDROID__
    if (st && st->codec && in && in->au_data && in->au_size > 0) {
        ssize_t in_idx = mc.dequeueInputBuffer(st->codec, 5000);
        if (in_idx >= 0) {
            size_t in_cap = 0;
            uint8_t *in_buf = mc.getInputBuffer(st->codec, (size_t)in_idx, &in_cap);
            if (in_buf && in_cap > 0) {
                size_t copy_sz = (size_t)in->au_size;
                if (copy_sz > in_cap) copy_sz = in_cap;
                memcpy(in_buf, in->au_data, copy_sz);
                uint64_t pts_us = in->pts_data ? in->pts_data : (st->frame_index * 16667ULL);
                mc.queueInputBuffer(st->codec, (size_t)in_idx, 0, copy_sz, pts_us, 0);
            }
        }
        for (int attempt = 0; attempt < 4; ++attempt) {
            AMediaCodecBufferInfo info;
            memset(&info, 0, sizeof(info));
            ssize_t out_idx = mc.dequeueOutputBuffer(st->codec, &info, attempt == 0 ? 8000 : 1000);
            if (out_idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat *ofmt = mc.getOutputFormat(st->codec);
                if (ofmt) {
                    mc.formatGetInt32(ofmt, "width", &st->out_w);
                    mc.formatGetInt32(ofmt, "height", &st->out_h);
                    if (!mc.formatGetInt32(ofmt, "stride", &st->out_stride))
                        st->out_stride = st->out_w;
                    if (!mc.formatGetInt32(ofmt, "slice-height", &st->out_slice_h) || st->out_slice_h < st->out_h)
                        st->out_slice_h = st->out_h;
                    mc.formatGetInt32(ofmt, "color-format", &st->out_color_fmt);
                    fprintf(stderr, "Runtime: AMediaCodec output format %dx%d stride=%d slice=%d fmt=%d\n",
                            st->out_w, st->out_h, st->out_stride, st->out_slice_h, st->out_color_fmt);
                    mc.formatDelete(ofmt);
                }
                continue;
            }
            if (out_idx == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (out_idx >= 0) {
                size_t out_cap = 0;
                uint8_t *src = mc.getOutputBuffer(st->codec, (size_t)out_idx, &out_cap);
                if (src && fb && fb->frame_buffer && fb->frame_buffer_size > 0) {
                    uint32_t copy_w = (st->out_w > 0 && (uint32_t)st->out_w <= w) ? (uint32_t)st->out_w : w;
                    uint32_t copy_h = (st->out_h > 0 && (uint32_t)st->out_h <= h) ? (uint32_t)st->out_h : h;
                    uint32_t src_stride = (st->out_stride >= (int32_t)copy_w) ? (uint32_t)st->out_stride : copy_w;
                    uint32_t src_slice = (st->out_slice_h >= (int32_t)copy_h) ? (uint32_t)st->out_slice_h : copy_h;
                    uint64_t dst_y_bytes = (uint64_t)w * (uint64_t)h;
                    uint64_t dst_uv_bytes = dst_y_bytes / 2u;
                    if (dst_y_bytes + dst_uv_bytes <= fb->frame_buffer_size &&
                        (size_t)info.offset + (size_t)src_stride * (size_t)src_slice + (size_t)src_stride * (size_t)(copy_h / 2u) <= out_cap) {
                        const uint8_t *src_y = src + info.offset;
                        const uint8_t *src_uv = src_y + (size_t)src_stride * (size_t)src_slice;
                        uint8_t *dst_y = (uint8_t *)fb->frame_buffer;
                        uint8_t *dst_uv = dst_y + dst_y_bytes;
                        if (src_stride == w && copy_w == w) {
                            memcpy(dst_y, src_y, (size_t)w * (size_t)copy_h);
                            memcpy(dst_uv, src_uv, (size_t)w * (size_t)(copy_h / 2u));
                        } else {
                            for (uint32_t y = 0; y < copy_h; ++y)
                                memcpy(dst_y + (size_t)y * w, src_y + (size_t)y * src_stride, copy_w);
                            for (uint32_t y = 0; y < copy_h / 2u; ++y)
                                memcpy(dst_uv + (size_t)y * w, src_uv + (size_t)y * src_stride, copy_w);
                        }
                        decoded_ok = 1;
                        st->decoded_frames++;
                    }
                }
                mc.releaseOutputBuffer(st->codec, (size_t)out_idx, false);
                break;
            }
            break;
        }
    }
#endif

    if (!decoded_ok && fb && fb->frame_buffer && fb->frame_buffer_size > 0) {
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
    (void)fb;
#ifdef __ANDROID__
    Videodec2DecoderState *st = (Videodec2DecoderState *)decoder;
    if (st && st->codec) mc.flush(st->codec);
#else
    (void)decoder;
#endif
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
