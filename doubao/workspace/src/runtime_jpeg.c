/* Minimal libSceJpegDec HLE for games that use the PS4 JPEG decoder.
 * Image decoding is provided by stb_image (public domain/MIT), built into this translation unit
 * so the Android runtime has no additional shared-library dependency.
 */
#define _GNU_SOURCE
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
/* stb_image / stb_image_write carry unused parameters in some helpers; the Android NDK build uses
 * -Werror, so silence that diagnostic around the vendored headers only. */
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "../third_party/stb/stb_image.h"
#include "../third_party/stb/stb_image_write.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#include "runtime.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define JPEG_INVALID_ADDR ((int32_t)0x80650001)
#define JPEG_INVALID_SIZE ((int32_t)0x80650002)
#define JPEG_INVALID_PARAM ((int32_t)0x80650003)
#define JPEG_INVALID_HANDLE ((int32_t)0x80650004)
#define JPEG_INVALID_WORK_MEMORY ((int32_t)0x80650005)
#define JPEG_EXCEED_MAX_WIDTH ((int32_t)0x80650006)
#define JPEG_INVALID_DATA ((int32_t)0x80650010)
#define JPEG_DECODE_ERROR ((int32_t)0x80650012)
#define JPEG_OK 0

typedef struct {
    uint32_t size;
    uint32_t decode_mode;
    uint32_t max_width;
} JpegCreateParam;

typedef struct {
    const void *jpeg_addr;
    uint32_t jpeg_size;
    uint16_t decode_mode;
    uint16_t downscale_ratio;
} JpegParseParam;

typedef struct {
    uint32_t image_width;
    uint32_t image_height;
    uint16_t color_space;
    uint16_t num_components;
    uint8_t component_id[4];
    uint8_t sampling_factor[4];
    uint32_t decode_mode;
    uint32_t required_decode_mode;
    uint32_t output_width;
    uint32_t output_height;
} JpegImageInfo;

typedef struct {
    const void *jpeg_addr;
    void *image_addr;
    void *aux_addr;
    uint32_t jpeg_size;
    uint32_t image_size;
    uint32_t aux_size;
    uint16_t decode_mode;
    uint16_t downscale_ratio;
    uint16_t pixel_format;
    uint16_t alpha_value;
    uint32_t image_pitch;
} JpegDecodeParam;

typedef struct {
    void *self;
    uint32_t handle_size;
    uint32_t decode_mode;
    uint32_t max_width;
    uint32_t stride_or_aux;
} JpegHandle;

_Static_assert(sizeof(JpegCreateParam) == 12, "JpegCreateParam ABI");
_Static_assert(sizeof(JpegParseParam) == 16, "JpegParseParam ABI");
_Static_assert(sizeof(JpegImageInfo) == 36, "JpegImageInfo ABI");
_Static_assert(sizeof(JpegDecodeParam) == 48, "JpegDecodeParam ABI");
_Static_assert(sizeof(JpegHandle) == 24, "JpegHandle ABI");

static int ratio_valid(uint16_t ratio) {
    return ratio == 1 || ratio == 2 || ratio == 4 || ratio == 8;
}

static int parse_sof(const uint8_t *data, uint32_t size, JpegImageInfo *info) {
    if (!data || size < 4 || data[0] != 0xff || data[1] != 0xd8) return JPEG_INVALID_DATA;
    uint32_t pos = 2;
    while (pos < size) {
        while (pos < size && data[pos] != 0xff) ++pos;
        while (pos < size && data[pos] == 0xff) ++pos;
        if (pos >= size) break;
        const uint8_t marker = data[pos++];
        if (marker == 0xd9 || marker == 0xda) break;
        if (marker == 0x00 || marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
        if (pos + 2 > size) return JPEG_INVALID_DATA;
        const uint16_t seg_size = (uint16_t)((data[pos] << 8) | data[pos + 1]);
        if (seg_size < 2 || seg_size > size - pos) return JPEG_INVALID_DATA;
        if ((marker >= 0xc0 && marker <= 0xc3) || (marker >= 0xc5 && marker <= 0xc7) ||
            (marker >= 0xc9 && marker <= 0xcb) || (marker >= 0xcd && marker <= 0xcf)) {
            if (seg_size < 8) return JPEG_INVALID_DATA;
            const uint8_t *sof = data + pos;
            const uint16_t height = (uint16_t)((sof[3] << 8) | sof[4]);
            const uint16_t width = (uint16_t)((sof[5] << 8) | sof[6]);
            const uint8_t components = sof[7];
            if (!width || !height || !components || components > 4 || seg_size < 8u + 3u * components)
                return JPEG_INVALID_DATA;
            memset(info, 0, sizeof(*info));
            info->image_width = width;
            info->image_height = height;
            info->num_components = components;
            for (uint8_t i = 0; i < components; ++i) {
                info->component_id[i] = sof[8 + 3 * i];
                info->sampling_factor[i] = sof[9 + 3 * i];
            }
            info->color_space = components == 1 ? 2 : components == 3 ? 1 : 0;
            return JPEG_OK;
        }
        pos += seg_size;
    }
    return JPEG_DECODE_ERROR;
}

static uint32_t required_mode(const JpegImageInfo *info) {
    if (info->color_space == 2) return 1;
    if (info->color_space != 1) return 0;
    uint32_t max_h = 1, density = 0;
    for (uint16_t i = 0; i < info->num_components; ++i) {
        const uint8_t h = info->sampling_factor[i] >> 4;
        const uint8_t v = info->sampling_factor[i] & 0xf;
        if (h > max_h) max_h = h;
        if (i < 3) density += (uint32_t)h * v;
    }
    const uint32_t scale = max_h ? 96 / (max_h * 8) : 12;
    return density * scale < 0x25 ? 1 : 2;
}

static void finish_info(JpegImageInfo *info, uint32_t mode, uint16_t ratio) {
    info->decode_mode = mode;
    info->required_decode_mode = required_mode(info);
    info->output_width = (info->image_width + ratio - 1) / ratio;
    info->output_height = (info->image_height + ratio - 1) / ratio;
}

static ABI int32_t jpeg_query_memory_size(const JpegCreateParam *param) {
    if (!param) return JPEG_INVALID_ADDR;
    if (param->size != sizeof(*param)) return JPEG_INVALID_SIZE;
    if (param->decode_mode < 1 || param->decode_mode > 2 || !param->max_width || param->max_width > 0xffff)
        return JPEG_INVALID_PARAM;
    uint32_t aligned = (param->max_width + 0x1f) & ~0x1f;
    aligned |= 0x10;
    const uint64_t size = (param->decode_mode == 2 ? (uint64_t)(aligned << 5) * 5 : (uint64_t)(aligned << 4) * 3)
                        + (uint64_t)aligned * 6 + 0x7360;
    return size > INT32_MAX ? JPEG_INVALID_SIZE : (int32_t)size;
}

static ABI int32_t jpeg_create(const JpegCreateParam *param, void *memory, uint32_t memory_size,
                               JpegHandle **out_handle) {
    if (!param || !memory || !out_handle) return JPEG_INVALID_ADDR;
    const int32_t required = jpeg_query_memory_size(param);
    if (required < 0) return required;
    if (memory_size < (uint32_t)required) return JPEG_INVALID_SIZE;
    const uintptr_t raw = (uintptr_t)memory;
    if (raw > UINTPTR_MAX - 31) return JPEG_INVALID_WORK_MEMORY;
    const uintptr_t aligned = (raw + 31) & ~(uintptr_t)31;
    if (aligned - raw > memory_size || sizeof(JpegHandle) > memory_size - (aligned - raw))
        return JPEG_INVALID_WORK_MEMORY;
    JpegHandle *handle = (JpegHandle *)aligned;
    handle->self = handle;
    handle->handle_size = sizeof(*param);
    handle->decode_mode = param->decode_mode;
    handle->max_width = (param->max_width + 0x1f) & ~0x1f;
    handle->stride_or_aux = 0;
    *out_handle = handle;
    return JPEG_OK;
}

static ABI int32_t jpeg_delete(JpegHandle *handle) {
    if (!handle || ((uintptr_t)handle & 31) || handle->self != handle) return JPEG_INVALID_HANDLE;
    handle->self = NULL;
    return JPEG_OK;
}

static ABI int32_t jpeg_parse_header(const JpegParseParam *param, JpegImageInfo *image_info) {
    if (!param || !param->jpeg_addr || !image_info) return JPEG_INVALID_ADDR;
    if (!param->jpeg_size || param->jpeg_size > INT_MAX) return JPEG_INVALID_SIZE;
    if (param->decode_mode > 1 || !ratio_valid(param->downscale_ratio)) return JPEG_INVALID_PARAM;
    JpegImageInfo result;
    const int32_t status = parse_sof((const uint8_t *)param->jpeg_addr, param->jpeg_size, &result);
    if (status) return status;
    finish_info(&result, param->decode_mode, param->downscale_ratio);
    *image_info = result;
    return JPEG_OK;
}

static uint8_t clamp_byte(int value) {
    if (value < 0) return 0;
    if (value > 255) return 255;
    return (uint8_t)value;
}

static ABI int32_t jpeg_decode(JpegHandle *handle, const JpegDecodeParam *param, JpegImageInfo *image_info) {
    if (!handle || ((uintptr_t)handle & 31) || handle->self != handle) return JPEG_INVALID_HANDLE;
    if (!param || !param->jpeg_addr || !param->image_addr) return JPEG_INVALID_ADDR;
    if (!param->jpeg_size || !param->image_size || param->jpeg_size > INT_MAX) return JPEG_INVALID_SIZE;
    if (param->decode_mode > 1 || !ratio_valid(param->downscale_ratio) ||
        (param->pixel_format != 0 && param->pixel_format != 1 && param->pixel_format != 10 && param->pixel_format != 11) ||
        param->alpha_value > 255) return JPEG_INVALID_PARAM;

    int width = 0, height = 0, source_channels = 0;
    stbi_uc *decoded = stbi_load_from_memory((const stbi_uc *)param->jpeg_addr, (int)param->jpeg_size,
                                             &width, &height, &source_channels, 4);
    if (!decoded) return JPEG_DECODE_ERROR;
    if (width <= 0 || height <= 0 || (uint32_t)width > handle->max_width) {
        stbi_image_free(decoded);
        return JPEG_EXCEED_MAX_WIDTH;
    }
    const uint32_t ratio = param->downscale_ratio;
    const uint32_t out_w = ((uint32_t)width + ratio - 1) / ratio;
    const uint32_t out_h = ((uint32_t)height + ratio - 1) / ratio;
    const uint64_t min_pitch = param->pixel_format == 10
        ? ((uint64_t)(out_w + 1) / 2) * 4
        : (uint64_t)out_w * (param->pixel_format == 11 ? 1 : 4);
    const uint32_t pitch = param->image_pitch ? param->image_pitch : (uint32_t)min_pitch;
    if (pitch < min_pitch || (param->pixel_format != 11 && (pitch & 3)) ||
        (uint64_t)pitch * out_h > param->image_size) {
        stbi_image_free(decoded);
        return JPEG_INVALID_SIZE;
    }

    uint8_t *dst = (uint8_t *)param->image_addr;
    for (uint32_t y = 0; y < out_h; ++y) {
        uint8_t *row = dst + (size_t)y * pitch;
        const uint32_t sy = y * ratio;
        for (uint32_t x = 0; x < out_w; ++x) {
            const uint32_t sx = x * ratio;
            const stbi_uc *src = decoded + ((size_t)sy * width + sx) * 4;
            if (param->pixel_format == 0 || param->pixel_format == 1) {
                uint8_t *pixel = row + (size_t)x * 4;
                pixel[0] = src[param->pixel_format == 1 ? 2 : 0];
                pixel[1] = src[1];
                pixel[2] = src[param->pixel_format == 1 ? 0 : 2];
                pixel[3] = param->alpha_value ? (uint8_t)param->alpha_value : src[3];
            } else if (param->pixel_format == 11) {
                row[x] = (uint8_t)((src[0] * 77u + src[1] * 150u + src[2] * 29u) >> 8);
            } else {
                /* Y8U8Y8V8: packed 4:2:2 pairs (Y0, U, Y1, V). */
                const stbi_uc *pair = decoded + ((size_t)sy * width + (sx & ~1u)) * 4;
                const int r0 = pair[0], g0 = pair[1], b0 = pair[2];
                const stbi_uc *second = (sx + 1 < (uint32_t)width) ? pair + 4 : pair;
                const int r1 = second[0], g1 = second[1], b1 = second[2];
                const int yy = (sx & 1) ? (r1 * 77 + g1 * 150 + b1 * 29) >> 8 : (r0 * 77 + g0 * 150 + b0 * 29) >> 8;
                const int u = ((-43 * r0 - 85 * g0 + 128 * b0) >> 8) + 128;
                const int v = ((128 * r0 - 107 * g0 - 21 * b0) >> 8) + 128;
                const size_t base = (size_t)(x & ~1u) * 2;
                row[base + (x & 1 ? 2 : 0)] = clamp_byte(yy);
                if (!(x & 1)) { row[base + 1] = clamp_byte(u); row[base + 3] = clamp_byte(v); }
            }
        }
    }
    stbi_image_free(decoded);

    if (image_info) {
        JpegImageInfo result;
        memset(&result, 0, sizeof(result));
        result.image_width = (uint32_t)width;
        result.image_height = (uint32_t)height;
        result.color_space = source_channels == 1 ? 2 : 1;
        result.num_components = (uint16_t)source_channels;
        result.component_id[0] = 1; result.component_id[1] = 2; result.component_id[2] = 3;
        result.sampling_factor[0] = 0x22; result.sampling_factor[1] = 0x11; result.sampling_factor[2] = 0x11;
        finish_info(&result, param->decode_mode, param->downscale_ratio);
        *image_info = result;
    }
    return (int32_t)((out_w << 16) | (out_h & 0xffff));
}

static ABI int32_t jpeg_decode_input_control(JpegHandle *handle, const JpegDecodeParam *param,
                                              JpegImageInfo *image_info) {
    return jpeg_decode(handle, param, image_info);
}

/* ============================================================================
 * libSceJpegEnc + libSceContentExport HLE (PV Watch Mode Screenshot Export)
 * ============================================================================ */
#define JPEG_ENC_MIN_MEM 0x800u
#define JPEG_ENC_MAGIC 0x4A454E43u

typedef struct {
    uint32_t size;
    uint32_t attr;
} JpegEncCreateParam;

typedef struct JpegEncHandle {
    struct JpegEncHandle *self;
    uint32_t magic;
    uint32_t reserved;
} JpegEncHandle;

typedef struct {
    const void *image;
    void *jpeg;
    uint32_t image_size;
    uint32_t jpeg_size;
    uint32_t image_width;
    uint32_t image_height;
    uint32_t image_pitch;
    uint16_t pixel_format;
    uint16_t encode_mode;
    uint16_t color_space;
    uint8_t sampling_type;
    uint8_t compression_ratio;
    int32_t restart_interval;
} JpegEncEncodeParam;

typedef struct {
    uint32_t size;
    uint32_t height;
} JpegEncOutputInfo;

_Static_assert(sizeof(JpegEncCreateParam) == 0x8, "OrbisJpegEncCreateParam layout");
_Static_assert(sizeof(JpegEncHandle) == 0x10, "OrbisJpegEncHandleInternal layout");
_Static_assert(sizeof(JpegEncEncodeParam) == 0x30, "OrbisJpegEncEncodeParam layout");
_Static_assert(sizeof(JpegEncOutputInfo) == 0x8, "OrbisJpegEncOutputInfo layout");

typedef struct {
    uint8_t *dst;
    size_t cap;
    size_t used;
    int overflow;
} JpegMemSink;

static void jpeg_mem_write(void *context, void *data, int size) {
    JpegMemSink *s = (JpegMemSink *)context;
    if (!s || size <= 0) return;
    size_t n = (size_t)size;
    if (s->used + n > s->cap) {
        s->overflow = 1;
        return;
    }
    memcpy(s->dst + s->used, data, n);
    s->used += n;
}

static pthread_mutex_t g_export_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *g_last_jpeg_buf = NULL;
static size_t g_last_jpeg_size = 0;
static int g_last_jpeg_exported = 1;
static unsigned g_export_serial = 0;

static void ensure_dir_recursive(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void resolve_screenshot_dir(char *out, size_t outsz) {
    const char *env = getenv("BB_SCREENSHOT_DIR");
    if (env && env[0]) {
        snprintf(out, outsz, "%s", env);
        return;
    }
    /* Allow user-configured custom screenshot folder via diva-paths.ini or bbport.ini */
    const char *ini_files[2] = {"diva-paths.ini", "bbport.ini"};
    for (int k = 0; k < 2; ++k) {
        FILE *ini = fopen(ini_files[k], "r");
        if (!ini) continue;
        char line[1024];
        while (fgets(line, sizeof(line), ini)) {
            if (!strncmp(line, "screenshot_dir=", 15)) {
                char *val = line + 15;
                val[strcspn(val, "\r\n")] = 0;
                while (*val == ' ' || *val == '\t') ++val;
                if (*val) {
                    snprintf(out, outsz, "%s", val);
                    fclose(ini);
                    return;
                }
            }
        }
        fclose(ini);
    }
    snprintf(out, outsz, "/storage/emulated/0/Pictures/DIVA");
}

static uint64_t g_content_update_id = 1;

static int save_screenshot_jpeg_locked(const void *data, size_t size) {
    if (!data || size < 4) return -1;
    char primary_dir[1024], fallback_dir[1024];
    resolve_screenshot_dir(primary_dir, sizeof(primary_dir));
    snprintf(fallback_dir, sizeof(fallback_dir), "%s/screenshots", runtime_file_user_dir());
    const char *dirs[2] = {primary_dir, fallback_dir};

    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    unsigned seq = ++g_export_serial;

    for (int i = 0; i < 2; ++i) {
        ensure_dir_recursive(dirs[i]);
        char out_path[1200];
        snprintf(out_path, sizeof(out_path),
                 "%s/DIVA_%04d%02d%02d_%02d%02d%02d_%03u.jpg",
                 dirs[i],
                 tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                 tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, seq % 1000u);
        FILE *f = fopen(out_path, "wb");
        if (!f) continue;
        size_t w = fwrite(data, 1, size, f);
        int ok = (w == size && fclose(f) == 0);
        if (ok) {
            ++g_content_update_id;
            printf("Runtime: Screenshot auto-exported -> %s (%zu bytes)\n", out_path, size);
            return 0;
        }
        fclose(f);
    }
    fprintf(stderr, "Runtime: Screenshot auto-export failed (errno=%d)\n", errno);
    return -1;
}

static ABI int32_t jpeg_enc_query_memory_size(const JpegEncCreateParam *param) {
    if (!param) return JPEG_INVALID_ADDR;
    if (param->size != sizeof(*param)) return JPEG_INVALID_SIZE;
    return (int32_t)JPEG_ENC_MIN_MEM;
}

static ABI int32_t jpeg_enc_create(const JpegEncCreateParam *param, void *memory,
                                   uint32_t memory_size, JpegEncHandle **handle) {
    if (!param || !memory || !handle) return JPEG_INVALID_ADDR;
    if (param->size != sizeof(*param) || memory_size < JPEG_ENC_MIN_MEM) return JPEG_INVALID_SIZE;
    uintptr_t aligned = ((uintptr_t)memory + 0x1Fu) & ~(uintptr_t)0x1Fu;
    JpegEncHandle *h = (JpegEncHandle *)aligned;
    h->self = h;
    h->magic = JPEG_ENC_MAGIC;
    h->reserved = 0;
    *handle = h;
    return JPEG_OK;
}

static ABI int32_t jpeg_enc_delete(JpegEncHandle *handle) {
    if (!handle || handle->self != handle) return JPEG_INVALID_HANDLE;
    handle->self = NULL;
    handle->magic = 0;
    return JPEG_OK;
}

/* Weakly resolved from libbbgpu.so so headless/unit tests still link cleanly. */
extern int bbgpu_capture_frame_rgba(uint8_t *out_rgba, uint32_t max_bytes,
                                    uint32_t *out_w, uint32_t *out_h,
                                    uint32_t *out_is_bgra) __attribute__((weak));

static int buffer_is_all_black(const uint8_t *buf, uint32_t w, uint32_t h, uint32_t pitch,
                               uint16_t fmt) {
    /* Sample 64 points across the frame; if any RGB/Y byte is non-zero, it has real pixels. */
    const uint32_t step_y = h > 8 ? h / 8 : 1;
    const uint32_t step_x = w > 8 ? w / 8 : 1;
    for (uint32_t y = step_y / 2; y < h; y += step_y) {
        const uint8_t *row = buf + (size_t)y * pitch;
        for (uint32_t x = step_x / 2; x < w; x += step_x) {
            if (fmt == 11) {
                if (row[x] != 0) return 0;
            } else if (fmt == 0 || fmt == 1) {
                if (row[x * 4 + 0] || row[x * 4 + 1] || row[x * 4 + 2]) return 0;
            } else {
                if (row[x * 2] != 0) return 0;
            }
        }
    }
    return 1;
}

static ABI int32_t jpeg_enc_encode(JpegEncHandle *handle, const JpegEncEncodeParam *param,
                                   JpegEncOutputInfo *output_info) {
    if (!handle || handle->self != handle) return JPEG_INVALID_HANDLE;
    if (!param || !param->image || !param->jpeg) return JPEG_INVALID_ADDR;
    if (!param->image_width || !param->image_height || !param->image_size || !param->jpeg_size ||
        !param->image_pitch) {
        return JPEG_INVALID_PARAM;
    }

    uint32_t w = param->image_width;
    uint32_t h = param->image_height;
    uint32_t pitch = param->image_pitch;
    uint16_t fmt = param->pixel_format;
    const uint8_t *src_base = (const uint8_t *)param->image;
    uint8_t *captured_rgba = NULL;

    /* If guest CPU memory at param->image is all zeros (GPU-only VRAM render target not read back),
     * grab the live presented Vulkan frame directly from libbbgpu.so! */
    if (bbgpu_capture_frame_rgba && buffer_is_all_black(src_base, w, h, pitch, fmt)) {
        const uint32_t cap_max = 1920u * 1080u * 4u;
        captured_rgba = (uint8_t *)malloc(cap_max);
        if (captured_rgba) {
            uint32_t cw = 0, ch = 0, is_bgra = 0;
            if (bbgpu_capture_frame_rgba(captured_rgba, cap_max, &cw, &ch, &is_bgra) &&
                cw > 0 && ch > 0) {
                src_base = captured_rgba;
                w = cw;
                h = ch;
                pitch = cw * 4u;
                fmt = is_bgra ? 1u : 0u;
                printf("Runtime: sceJpegEncEncode captured live Vulkan frame %ux%u (%s)\n",
                       w, h, is_bgra ? "BGRA" : "RGBA");
            } else {
                free(captured_rgba);
                captured_rgba = NULL;
            }
        }
    }

    const int comp = (fmt == 11) ? 1 : 3;
    uint8_t *packed = (uint8_t *)malloc((size_t)w * h * (size_t)comp);
    if (!packed) {
        free(captured_rgba);
        return JPEG_DECODE_ERROR;
    }

    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t *srow = src_base + (size_t)y * pitch;
        uint8_t *drow = packed + (size_t)y * w * (size_t)comp;
        if (fmt == 0) { /* R8G8B8A8 */
            for (uint32_t x = 0; x < w; ++x) {
                drow[x * 3 + 0] = srow[x * 4 + 0];
                drow[x * 3 + 1] = srow[x * 4 + 1];
                drow[x * 3 + 2] = srow[x * 4 + 2];
            }
        } else if (fmt == 1) { /* B8G8R8A8 */
            for (uint32_t x = 0; x < w; ++x) {
                drow[x * 3 + 0] = srow[x * 4 + 2];
                drow[x * 3 + 1] = srow[x * 4 + 1];
                drow[x * 3 + 2] = srow[x * 4 + 0];
            }
        } else if (fmt == 11) { /* Y8 */
            memcpy(drow, srow, w);
        } else { /* Y8U8Y8V8 (4:2:2) */
            for (uint32_t x = 0; x < w; ++x) {
                const size_t base = (size_t)(x & ~1u) * 2;
                const int yy = srow[base + ((x & 1u) ? 2 : 0)];
                const int uu = (int)srow[base + 1] - 128;
                const int vv = (int)srow[base + 3] - 128;
                drow[x * 3 + 0] = clamp_byte(yy + ((359 * vv) >> 8));
                drow[x * 3 + 1] = clamp_byte(yy - ((88 * uu + 183 * vv) >> 8));
                drow[x * 3 + 2] = clamp_byte(yy + ((454 * uu) >> 8));
            }
        }
    }
    free(captured_rgba);

    JpegMemSink sink = {(uint8_t *)param->jpeg, param->jpeg_size, 0, 0};
    const int quality = 92;
    int ok = stbi_write_jpg_to_func(jpeg_mem_write, &sink, (int)w, (int)h, comp, packed, quality);
    free(packed);
    if (!ok || sink.overflow || sink.used == 0) {
        return JPEG_DECODE_ERROR;
    }

    if (output_info) {
        output_info->size = (uint32_t)sink.used;
        output_info->height = h;
    }

    /* Cache encoded JPEG for sceContentExportFromData / sceContentExportFinish auto-export. */
    pthread_mutex_lock(&g_export_lock);
    uint8_t *copy = (uint8_t *)malloc(sink.used);
    if (copy) {
        memcpy(copy, param->jpeg, sink.used);
        free(g_last_jpeg_buf);
        g_last_jpeg_buf = copy;
        g_last_jpeg_size = sink.used;
        g_last_jpeg_exported = 0;
    }
    pthread_mutex_unlock(&g_export_lock);

    printf("Runtime: sceJpegEncEncode %ux%u fmt=%u -> %zu bytes\n", w, h, param->pixel_format, sink.used);
    return JPEG_OK;
}

static ABI int32_t content_export_init(const void *param) { (void)param; return 0; }
static ABI int32_t content_export_term(void) { return 0; }
static ABI int32_t content_export_start(const void *param) { (void)param; return 0; }

static ABI int32_t content_export_from_data(const void *param, const void *data, size_t data_size) {
    (void)param;
    pthread_mutex_lock(&g_export_lock);
    if (data && data_size >= 4) {
        const uint8_t *b = (const uint8_t *)data;
        if (b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) {
            save_screenshot_jpeg_locked(data, data_size);
            g_last_jpeg_exported = 1;
            pthread_mutex_unlock(&g_export_lock);
            return 0;
        }
    }
    if (g_last_jpeg_buf && g_last_jpeg_size > 0 && !g_last_jpeg_exported) {
        save_screenshot_jpeg_locked(g_last_jpeg_buf, g_last_jpeg_size);
        g_last_jpeg_exported = 1;
    }
    pthread_mutex_unlock(&g_export_lock);
    return 0;
}

static ABI int32_t content_export_finish(const void *param) {
    (void)param;
    pthread_mutex_lock(&g_export_lock);
    if (g_last_jpeg_buf && g_last_jpeg_size > 0 && !g_last_jpeg_exported) {
        save_screenshot_jpeg_locked(g_last_jpeg_buf, g_last_jpeg_size);
        g_last_jpeg_exported = 1;
    }
    pthread_mutex_unlock(&g_export_lock);
    return 0;
}

/* ============================================================================
 * libSceContentSearch HLE (Custom Screenshot Folder -> PV / Rhythm Loading Screen)
 * ============================================================================ */
#define CS_INFO_STRIDE 2400u
#define CS_PATH_OFFSET 24u

typedef struct {
    char name[256];
    time_t mtime;
} CsEntry;

static int is_supported_image_name(const char *name) {
    if (!name || name[0] == '.') return 0;
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    char ext[16] = {0};
    for (size_t i = 0; dot[i] && i + 1 < sizeof(ext); ++i) {
        ext[i] = (char)tolower((unsigned char)dot[i]);
    }
    return !strcmp(ext, ".jpg") || !strcmp(ext, ".jpeg") || !strcmp(ext, ".png");
}

static int cs_cmp_newest(const void *a, const void *b) {
    const CsEntry *x = (const CsEntry *)a;
    const CsEntry *y = (const CsEntry *)b;
    if (x->mtime != y->mtime) return (y->mtime > x->mtime) - (y->mtime < x->mtime);
    return strcmp(x->name, y->name);
}

static size_t scan_screenshot_entries(char *mounted_dir, size_t dirsz, CsEntry **out_entries,
                                      uint64_t *out_sig) {
    resolve_screenshot_dir(mounted_dir, dirsz);
    ensure_dir_recursive(mounted_dir);
    runtime_file_mount("/screenshots", mounted_dir);

    DIR *d = opendir(mounted_dir);
    if (!d) {
        if (out_entries) *out_entries = NULL;
        if (out_sig) *out_sig = 0;
        return 0;
    }
    CsEntry *list = NULL;
    size_t count = 0, cap = 0;
    uint64_t sig = 1469598103934665603ULL;
    for (struct dirent *e; (e = readdir(d));) {
        if (!is_supported_image_name(e->d_name)) continue;
        char full[1400];
        snprintf(full, sizeof(full), "%s/%s", mounted_dir, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 16) continue;
        sig ^= (uint64_t)st.st_mtime ^ ((uint64_t)st.st_size << 16);
        sig *= 1099511628211ULL;
        if (out_entries) {
            if (count == cap) {
                cap = cap ? cap * 2 : 32;
                CsEntry *nl = (CsEntry *)realloc(list, cap * sizeof(*list));
                if (!nl) break;
                list = nl;
            }
            snprintf(list[count].name, sizeof(list[count].name), "%s", e->d_name);
            list[count].mtime = st.st_mtime;
        }
        ++count;
    }
    closedir(d);
    if (out_entries) {
        if (count > 1) qsort(list, count, sizeof(*list), cs_cmp_newest);
        *out_entries = list;
    }
    if (out_sig) *out_sig = sig ^ (uint64_t)count;
    return count;
}

static ABI int32_t content_search_init(const void *param) {
    (void)param;
    char dir[1024];
    resolve_screenshot_dir(dir, sizeof(dir));
    ensure_dir_recursive(dir);
    runtime_file_mount("/screenshots", dir);
    printf("Runtime: ContentSearch init -> /screenshots mounted at '%s'\n", dir);
    return 0;
}

static ABI int32_t content_search_term(void) { return 0; }

static ABI int32_t content_search_get_my_app_index(int32_t *out_idx) {
    if (out_idx) *out_idx = 1;
    return 0;
}

static ABI int32_t content_search_get_last_update_id(uint64_t *out_id) {
    static uint64_t last_sig = 0;
    char dir[1024];
    uint64_t sig = 0;
    size_t n = scan_screenshot_entries(dir, sizeof(dir), NULL, &sig);
    pthread_mutex_lock(&g_export_lock);
    if (n > 0 && sig != last_sig) {
        last_sig = sig;
        ++g_content_update_id;
    }
    if (out_id) *out_id = (n > 0) ? g_content_update_id : 0;
    pthread_mutex_unlock(&g_export_lock);
    return 0;
}

static ABI int32_t content_search_get_num(const void *ctx, uint32_t type, uint64_t *num_out,
                                          const void *opt) {
    (void)ctx; (void)opt;
    char dir[1024];
    size_t n = (type == 1) ? scan_screenshot_entries(dir, sizeof(dir), NULL, NULL) : 0;
    if (num_out) *num_out = (uint64_t)n;
    printf("Runtime: ContentSearch GetNumOfContent type=%u -> %zu ('%s')\n", type, n, dir);
    return 0;
}

static ABI int32_t content_search_search(const void *ctx, uint32_t type, const void *sort,
                                         uint32_t order, uint32_t offset, uint32_t limit,
                                         uint64_t *found_out, void *out_array, const void *opt) {
    (void)ctx; (void)sort; (void)order; (void)opt;
    if (found_out) *found_out = 0;
    if (type != 1 || !out_array || limit == 0) return 0;
    char dir[1024];
    CsEntry *entries = NULL;
    size_t total = scan_screenshot_entries(dir, sizeof(dir), &entries, NULL);
    uint64_t returned = 0;
    if (offset < total) {
        size_t avail = total - offset;
        size_t take = avail < limit ? avail : limit;
        for (size_t i = 0; i < take; ++i) {
            uint8_t *slot = (uint8_t *)out_array + i * CS_INFO_STRIDE;
            memset(slot, 0, CS_INFO_STRIDE);
            snprintf((char *)(slot + CS_PATH_OFFSET), 1024, "/screenshots/%s",
                     entries[offset + i].name);
        }
        returned = (uint64_t)take;
    }
    free(entries);
    if (found_out) *found_out = returned;
    printf("Runtime: ContentSearch SearchContent offset=%u limit=%u -> %llu/%zu\n",
           offset, limit, (unsigned long long)returned, total);
    return 0;
}

uintptr_t runtime_jpeg_resolve(const char *name) {
    static const RuntimeExport exports[] = {
        {"sceJpegDecQueryMemorySize", jpeg_query_memory_size},
        {"sceJpegDecCreate", jpeg_create},
        {"sceJpegDecDelete", jpeg_delete},
        {"sceJpegDecParseHeader", jpeg_parse_header},
        {"sceJpegDecDecode", jpeg_decode},
        {"sceJpegDecDecodeWithInputControl", jpeg_decode_input_control},
        {"sceJpegEncQueryMemorySize", jpeg_enc_query_memory_size},
        {"sceJpegEncCreate", jpeg_enc_create},
        {"sceJpegEncDelete", jpeg_enc_delete},
        {"sceJpegEncEncode", jpeg_enc_encode},
        {"sceContentExportInit", content_export_init},
        {"sceContentExportInit2", content_export_init},
        {"sceContentExportTerm", content_export_term},
        {"sceContentExportStart", content_export_start},
        {"sceContentExportFromData", content_export_from_data},
        {"sceContentExportFinish", content_export_finish},
        {"sceContentSearchInit", content_search_init},
        {"sceContentSearchTerm", content_search_term},
        {"sceContentSearchGetMyApplicationIndex", content_search_get_my_app_index},
        {"sceContentSearchGetContentLastUpdateId", content_search_get_last_update_id},
        {"sceContentSearchGetNumOfContent", content_search_get_num},
        {"sceContentSearchSearchContent", content_search_search},
    };
    return RUNTIME_LOOKUP(exports, name);
}
