/* libSceAudioOut on SDL3 audio streams. sceAudioOutOutput returns once per
 * buffer period on a steady clock, like PS4 hardware: FMOD's output thread
 * reads 256-frame slots out of its mixer's 512-frame ring, and returning in
 * bursts (whenever the device pulls a quantum) lets it overtake the mixer and
 * play stale halves - a click every 10.7 ms. The lowest SDL queue level of
 * each window is steered to two buffers (silence prefill on underrun, ±3%
 * cadence corrections), which also absorbs device clock drift. Without an audio device (headless runs, BB_AUDIO=none)
 * ports only follow the clock.
 * Android (BB_NO_SDL, runtime.h): no SDL. Each port queues its samples in a ring; a mixer thread
 * mixes the rings into s16 stereo 48 kHz in 512-frame periods and writes them to the FIFO the app
 * plays (BB_AUDIO_FIFO, AudioBridge.java), exactly what SDL's disk driver produced there. The
 * blocking write into the small pipe is the device clock, as the disk driver's was. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <math.h>
#ifndef BB_NO_SDL
#include <SDL3/SDL.h>
#endif

#define PORTS 25
#define ERR_NOT_OPENED ((int32_t)0x80260001)
#define ERR_INVALID_PORT ((int32_t)0x80260003)
#define ERR_INVALID_POINTER ((int32_t)0x80260004)
#define ERR_PORT_FULL ((int32_t)0x80260005)
#define ERR_INVALID_SIZE ((int32_t)0x80260006)
#define ERR_INVALID_FORMAT ((int32_t)0x80260007)
#define ERR_INVALID_FREQ ((int32_t)0x80260008)
#define ERR_INVALID_VOLUME ((int32_t)0x80260009)
#define ERR_INVALID_TYPE ((int32_t)0x8026000A)
#define ERR_ALREADY_INIT ((int32_t)0x8026000E)
#define ERR_NOT_INIT ((int32_t)0x8026000F)
#define VOLUME_0DB 32768

typedef struct {
    int used, type, channels, is_float, frames, sample_bytes, std_layout;
    int32_t volume[8];
#ifndef BB_NO_SDL
    SDL_AudioStream *stream;
#else
    unsigned char *ring; size_t ring_cap, ring_head, ring_len; pthread_mutex_t ring_lock;
#endif
    int sink;                       /* the port feeds the audio backend */
    uint64_t next_deadline_ns; /* next return of sceAudioOutOutput */
    int64_t adjust_ns; int window_min, window_count; /* queue level control */
    uint64_t last_output_us;
    pthread_mutex_t lock;
    FILE *dump;                     /* BB_AUDIO_DUMP: raw converted PCM per port */
    int stats;
    uint64_t stat_start_ns, stat_last_ns, stat_max_gap_ns; /* BB_AUDIO_STATS */
    unsigned stat_starved, stat_buffers; int stat_min_queued;
} Port;
typedef struct { uint16_t output; uint8_t channel, reserved; int16_t volume; uint16_t reroute; uint64_t flag, reserved64[2]; } PortState;
_Static_assert(sizeof(PortState)==32,"AudioOut port state layout");

static pthread_mutex_t table_lock=PTHREAD_MUTEX_INITIALIZER;
static Port ports[PORTS];
static int initialized, sdl_ready=-1;
static size_t buffers_out, ports_opened;

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000000u+(uint64_t)t.tv_nsec; }
static void sleep_until(uint64_t deadline) {
    struct timespec t={(time_t)(deadline/1000000000u),(long)(deadline%1000000000u)};
    while (clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&t,NULL)) {}
}
#ifndef BB_NO_SDL
static int audio_backend(void) {
    if (sdl_ready<0) {
        const char *mode=getenv("BB_AUDIO");
        sdl_ready = (!mode || strcmp(mode,"none")) && SDL_InitSubSystem(SDL_INIT_AUDIO);
        printf("Runtime: audio backend %s\n", sdl_ready ? SDL_GetCurrentAudioDriver() : "timer (silent)");
        /* SDL's disk driver (the Android app plays its file, a FIFO): the first device opened sets
         * the output format, so a fixed s16 stereo 48 kHz device is opened first and kept; the
         * game's ports join it and SDL converts and mixes them into it. */
        const char *driver=sdl_ready ? SDL_GetCurrentAudioDriver() : NULL;
        if (driver && !strcmp(driver,"disk")) {
            const SDL_AudioSpec spec={SDL_AUDIO_S16,2,48000};
            if (!SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec))
                fprintf(stderr,"Runtime: disk audio device failed (%s)\n",SDL_GetError());
            else printf("Runtime: audio output s16 stereo 48 kHz to %s\n",getenv("SDL_AUDIO_DISK_OUTPUT_FILE") ? getenv("SDL_AUDIO_DISK_OUTPUT_FILE") : "sdlaudio.raw");
        }
    }
    return sdl_ready;
}
static int sink_open(Port *p) {
    SDL_AudioSpec spec={p->is_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16, p->channels, 48000};
    p->stream=SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,NULL,NULL);
    if (p->stream) SDL_ResumeAudioStreamDevice(p->stream);
    else fprintf(stderr,"Runtime: SDL audio stream failed (%s); the port uses the timer sink\n",SDL_GetError());
    return p->stream!=NULL;
}
static void sink_close(Port *p) { if (p->stream) SDL_DestroyAudioStream(p->stream); p->stream=NULL; }
static int sink_queued(Port *p) { return SDL_GetAudioStreamQueued(p->stream); }
static void sink_put(Port *p, const void *data, int bytes) { SDL_PutAudioStreamData(p->stream,data,bytes); }
#else
#define MIX_FRAMES 512
#define FIFO_TARGET_BYTES 8192
static int fifo_fd=-1;
static pthread_mutex_t fifo_write_lock=PTHREAD_MUTEX_INITIALIZER;
static int audio_backend(void) {
    if (sdl_ready<0) {
        const char *mode=getenv("BB_AUDIO"), *path=getenv("BB_AUDIO_FIFO");
        sdl_ready=0;
        if ((!mode || strcmp(mode,"none")) && path && *path) {
            /* Non-blocking O_RDWR: never blocks if reader pauses, and lets us cap pipe backlog. */
            fifo_fd=open(path,O_RDWR|O_CLOEXEC|O_NONBLOCK);
            if (fifo_fd<0) fprintf(stderr,"Runtime: audio FIFO %s failed (%s)\n",path,strerror(errno));
            else {
#ifdef F_SETPIPE_SZ
                (void)fcntl(fifo_fd,F_SETPIPE_SZ,FIFO_TARGET_BYTES);
#endif
                sdl_ready=1;
            }
        }
#ifdef F_GETPIPE_SZ
        int psz = (sdl_ready && fifo_fd>=0) ? fcntl(fifo_fd,F_GETPIPE_SZ) : 0;
#else
        int psz = 0;
#endif
        printf("Runtime: audio backend %s (pipe_sz=%d)\n",sdl_ready ? "fifo (s16 stereo 48 kHz, low-latency)" : "timer (silent)", psz);
    }
    return sdl_ready;
}
/* Source samples (SDL channel order: FL FR FC LFE BL BR SL SR) of one frame to stereo. */
static void frame_to_stereo(const Port *p, const unsigned char *in, int *l, int *r) {
    float v[8];
    for (int c=0;c<p->channels;++c) {
        if (p->is_float) { float x; memcpy(&x,in+c*4,4); v[c]=x*32768.0f; }
        else { int16_t x; memcpy(&x,in+c*2,2); v[c]=x; }
    }
    float fl, fr;
    if (p->channels==1) fl=fr=v[0];
    else if (p->channels==2) { fl=v[0]; fr=v[1]; }
    else {
        /* 7.1 down to stereo: centre and surrounds at -3 / -6 dB, normalised so the sum cannot clip. */
        const float n=1.0f/2.7071f;
        fl=(v[0]+0.7071f*v[2]+0.5f*v[4]+0.5f*v[6])*n; fr=(v[1]+0.7071f*v[2]+0.5f*v[5]+0.5f*v[7])*n;
    }
    *l=(int)fl; *r=(int)fr;
}
static void fifo_write_bounded(const int16_t *samples, size_t byte_len) {
    if (fifo_fd<0 || !byte_len) return;
    pthread_mutex_lock(&fifo_write_lock);
    const unsigned char *at=(const unsigned char *)samples;
    size_t left=byte_len;
    int retries=0;
    while (left>0) {
        ssize_t n=write(fifo_fd,at,left);
        if (n>0) { at+=n; left-=(size_t)n; continue; }
        if (n<0 && errno==EINTR) continue;
        if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK) && retries<2) {
            /* Pipe reached its 4 KiB (~21 ms) cap because the reader fell behind: evict stale bytes
             * so audio stays locked to real time and latency can never accumulate. */
            unsigned char discard[FIFO_TARGET_BYTES];
            ssize_t d=read(fifo_fd,discard,left<sizeof(discard) ? left : sizeof(discard));
            (void)d;
            ++retries;
            continue;
        }
        break;
    }
    pthread_mutex_unlock(&fifo_write_lock);
}
/* Event-driven mix pump: mixes only when the primary active port actually submits audio frames,
 * eliminating the 64 KiB (~341 ms) boot zero-stuffing backlog. */
static void fifo_mix_pump(int32_t trigger_handle) {
    if (fifo_fd<0) return;
    int16_t out[MIX_FRAMES*2];
    int32_t acc[MIX_FRAMES*2];
    unsigned char frame[8*4];
    for (;;) {
        int chunk=0;
        pthread_mutex_lock(&table_lock);
        int master_id=-1;
        for (int id=0;id<PORTS;++id) {
            if (ports[id].used && ports[id].sink) { master_id=id; break; }
        }
        if (master_id<0 || (trigger_handle>=0 && (trigger_handle & 0xff)!=master_id)) {
            pthread_mutex_unlock(&table_lock);
            return;
        }
        Port *mp=&ports[master_id];
        const size_t mfb=(size_t)mp->channels*(size_t)mp->sample_bytes;
        pthread_mutex_lock(&mp->ring_lock);
        size_t avail_frames=mfb ? (mp->ring_len/mfb) : 0;
        pthread_mutex_unlock(&mp->ring_lock);
        if (avail_frames==0) {
            pthread_mutex_unlock(&table_lock);
            return;
        }
        chunk=avail_frames>MIX_FRAMES ? MIX_FRAMES : (int)avail_frames;
        memset(acc,0,sizeof(int32_t)*(size_t)chunk*2);
        for (int id=0;id<PORTS;++id) {
            Port *p=&ports[id];
            if (!p->used || !p->sink) continue;
            const size_t fb=(size_t)p->channels*(size_t)p->sample_bytes;
            pthread_mutex_lock(&p->ring_lock);
            for (int f=0;f<chunk && p->ring_len>=fb;++f) {
                for (size_t i=0;i<fb;++i) frame[i]=p->ring[(p->ring_head+i)%p->ring_cap];
                p->ring_head=(p->ring_head+fb)%p->ring_cap; p->ring_len-=fb;
                int l, r; frame_to_stereo(p,frame,&l,&r);
                acc[2*f]+=l; acc[2*f+1]+=r;
            }
            pthread_mutex_unlock(&p->ring_lock);
        }
        pthread_mutex_unlock(&table_lock);
        for (int i=0;i<chunk*2;++i) {
            float s=(float)acc[i];
            float a=s<0.0f ? -s : s;
            if (a>27852.8f) {
                /* Soft-knee limiter above -1.4 dBFS so overlapping BGM + SFX never hard-clip into pops. */
                float k=27852.8f + 4751.36f*tanhf((a-27852.8f)/4751.36f);
                s=s<0.0f ? -k : k;
            }
            int v=(int)lrintf(s);
            out[i]=(int16_t)(v>32767 ? 32767 : v<-32768 ? -32768 : v);
        }
        fifo_write_bounded(out,(size_t)chunk*4);
    }
}
static int sink_open(Port *p) {
    p->ring_cap=(size_t)p->frames*(size_t)p->channels*(size_t)p->sample_bytes*4;
    p->ring=malloc(p->ring_cap); p->ring_head=p->ring_len=0;
    if (!p->ring) return 0;
    pthread_mutex_init(&p->ring_lock,NULL);
    return 1;
}
static void sink_close(Port *p) {
    /* Under table_lock (audio_close), like fifo_mix_pump's walk: never touched after this. */
    p->sink=0; free(p->ring); p->ring=NULL;
}
static int sink_queued(Port *p) { pthread_mutex_lock(&p->ring_lock); int n=(int)p->ring_len; pthread_mutex_unlock(&p->ring_lock); return n; }
static void sink_put(Port *p, const void *data, int bytes) {
    if (bytes<=0) return;
    pthread_mutex_lock(&p->ring_lock);
    const size_t period_bytes=(size_t)p->frames*(size_t)p->channels*(size_t)p->sample_bytes;
    const size_t max_keep=period_bytes*4;
    if ((size_t)bytes<=p->ring_cap) {
        if (p->ring_len+(size_t)bytes>max_keep) {
            size_t drop=(p->ring_len+(size_t)bytes)-max_keep;
            if (drop>p->ring_len) drop=p->ring_len;
            p->ring_head=(p->ring_head+drop)%p->ring_cap;
            p->ring_len-=drop;
        }
        size_t tail=(p->ring_head+p->ring_len)%p->ring_cap;
        for (int i=0;i<bytes;++i) p->ring[(tail+(size_t)i)%p->ring_cap]=((const unsigned char *)data)[i];
        p->ring_len+=(size_t)bytes;
    }
    pthread_mutex_unlock(&p->ring_lock);
}
#endif
static int port_range(int type, int *first, int *last) {
    switch (type) {
    case 0: *first=0; *last=7; return 1;      /* main */
    case 1: *first=8; *last=8; return 1;      /* bgm */
    case 2: *first=9; *last=12; return 1;     /* voice */
    case 3: *first=13; *last=16; return 1;    /* personal */
    case 4: *first=17; *last=20; return 1;    /* pad speaker */
    case 126: *first=21; *last=22; return 1;  /* audio3d */
    case 127: *first=23; *last=24; return 1;  /* aux */
    default: return 0;
    }
}
static Port *port_of(int32_t handle, int32_t *error) {
    int id=handle & 0xff;
    if ((handle & 0x3f000000)!=0x20000000 || id>=PORTS) { *error=ERR_INVALID_PORT; return NULL; }
    if (!ports[id].used) { *error=ERR_NOT_OPENED; return NULL; }
    return &ports[id];
}

static ABI int32_t audio_init(void) {
    pthread_mutex_lock(&table_lock);
    int32_t r=initialized ? ERR_ALREADY_INIT : 0;
    initialized=1;
    pthread_mutex_unlock(&table_lock);
    return r;
}
static ABI int32_t audio_open(int32_t user, int32_t type, int32_t index, uint32_t length, uint32_t freq, uint32_t param) {
    (void)user; (void)index;
    if (!initialized) return ERR_NOT_INIT;
    if (!length || length>2048 || (length & 0xff)) return ERR_INVALID_SIZE;
    if (freq!=48000) return ERR_INVALID_FREQ;
    uint32_t format=param & 0xff;
    if (format>7) return ERR_INVALID_FORMAT;
    int first, last;
    if (!port_range(type,&first,&last)) return ERR_INVALID_TYPE;
    static const int channels[8]={1,2,8,1,2,8,8,8};
    pthread_mutex_lock(&table_lock);
    int id=-1;
    for (int i=first;i<=last;++i) if (!ports[i].used) { id=i; break; }
    if (id<0) { pthread_mutex_unlock(&table_lock); return ERR_PORT_FULL; }
    Port *p=&ports[id];
    memset(p,0,sizeof(*p));
    pthread_mutex_init(&p->lock,NULL);
    p->used=1; p->type=type; p->channels=channels[format]; p->is_float=format>=3 && format!=6;
    p->sample_bytes=p->is_float ? 4 : 2; p->frames=(int)length; p->std_layout=format>=6;
    for (int c=0;c<8;++c) p->volume[c]=VOLUME_0DB;
    if (audio_backend()) p->sink=sink_open(p);
    p->stats=getenv("BB_AUDIO_STATS")!=NULL;
    const char *dump=getenv("BB_AUDIO_DUMP");
    if (dump) {
        char path[4096];
        snprintf(path,sizeof(path),"%s.port%d.%dch.%s",dump,id,p->channels,p->is_float ? "f32" : "s16");
        p->dump=fopen(path,"wb");
    }
    ++ports_opened;
    pthread_mutex_unlock(&table_lock);
    printf("Runtime: audio port %d opened (type %d, %d ch, %s, %u frames)\n",id,type,p->channels,p->is_float ? "float" : "s16",length);
    return (type<<16) | id | 0x20000000;
}
static ABI int32_t audio_close(int32_t handle) {
    pthread_mutex_lock(&table_lock);
    int32_t error=0;
    Port *p=port_of(handle,&error);
    if (p) {
        pthread_mutex_lock(&p->lock);
        if (p->sink) sink_close(p);
        if (p->dump) fclose(p->dump);
        p->dump=NULL;
        p->sink=0; p->used=0;
        pthread_mutex_unlock(&p->lock);
    }
    pthread_mutex_unlock(&table_lock);
    return p ? 0 : error;
}
/* `pace`: wait for this port's next period. sceAudioOutOutputs waits once for all its ports. */
static int32_t output_port(int32_t handle, const void *data, int pace) {
    int32_t error=0;
    pthread_mutex_lock(&table_lock);
    Port *p=port_of(handle,&error);
    pthread_mutex_unlock(&table_lock);
    if (!p) return error;
    pthread_mutex_lock(&p->lock);
    size_t samples=(size_t)p->frames*(size_t)p->channels, bytes=samples*(size_t)p->sample_bytes;
    uint64_t period=(uint64_t)p->frames*1000000000u/48000u;
    if (data) {
        /* Apply per-channel volume and map PS4 8ch (L R C LFE SL SR BL BR) to SDL 7.1 order. */
        unsigned char converted[2048*8*4];
        static const int remap[8]={0,1,2,3,6,7,4,5};
        for (size_t f=0;f<(size_t)p->frames;++f) for (int c=0;c<p->channels;++c) {
            int target=p->channels==8 && !p->std_layout ? remap[c] : c;
            size_t from=f*(size_t)p->channels+(size_t)c, to=f*(size_t)p->channels+(size_t)target;
            float gain=(float)p->volume[c]/VOLUME_0DB;
            if (p->is_float) { float v; memcpy(&v,(const char *)data+from*4,4); v*=gain; memcpy(converted+to*4,&v,4); }
            else { int16_t v; memcpy(&v,(const char *)data+from*2,2); v=(int16_t)((float)v*gain); memcpy(converted+to*2,&v,2); }
        }
        if (p->dump) fwrite(converted,1,bytes,p->dump);
        if (p->stats) {
            uint64_t now=now_ns();
            if (!p->stat_start_ns) { p->stat_start_ns=now; p->stat_min_queued=1<<30; }
            else if (now-p->stat_last_ns>p->stat_max_gap_ns) p->stat_max_gap_ns=now-p->stat_last_ns;
            p->stat_last_ns=now; ++p->stat_buffers;
            if (p->sink) {
                int queued=sink_queued(p);
                if (queued<p->stat_min_queued) p->stat_min_queued=queued;
                if (queued==0) ++p->stat_starved;
            }
            if (now-p->stat_start_ns>=5000000000u) {
                printf("Audio stats port %d: %u buffers/5s (expected %u), max gap %.2f ms, min queued %d bytes, starved %u\n",
                       (int)(p-ports),p->stat_buffers,(unsigned)(5u*48000u/(unsigned)p->frames),p->stat_max_gap_ns/1e6,
                       p->stat_min_queued,p->stat_starved);
                p->stat_start_ns=now; p->stat_max_gap_ns=0; p->stat_starved=0; p->stat_buffers=0; p->stat_min_queued=1<<30;
            }
        }
        if (pace) {
            uint64_t now=now_ns();
            if (!p->next_deadline_ns || now>p->next_deadline_ns+8*period) p->next_deadline_ns=now; /* start or stall: restart cadence */
            else sleep_until(p->next_deadline_ns);
            p->next_deadline_ns+=period;
        }
        if (p->sink) {
#ifndef BB_NO_SDL
            /* The device drains the queue in quanta (21 ms on PipeWire), so the level
               is a sawtooth: its minimum over ~32 buffers is what gets controlled. */
            int low=2*(int)bytes, queued=sink_queued(p);
            if (queued<(int)bytes) {
                static const unsigned char silence[2048*8*4];
                sink_put(p,silence,low-queued<(int)bytes ? low-queued : (int)bytes);
                queued=low;
            }
            if (!p->window_count || queued<p->window_min) p->window_min=queued;
            if (++p->window_count==32) {
                p->adjust_ns=p->window_min>low+2*(int)bytes ? (int64_t)(period/32) : p->window_min<low ? -(int64_t)(period/32) : 0;
                p->window_count=0;
            }
            p->next_deadline_ns+=(uint64_t)p->adjust_ns;
#endif
            sink_put(p,converted,(int)bytes);
        }
        ++buffers_out;
    }
    p->last_output_us=now_ns()/1000;
    pthread_mutex_unlock(&p->lock);
    return data ? (int32_t)samples : 0;
}
static ABI int32_t audio_output(int32_t handle, const void *data) {
    int32_t r=output_port(handle,data,1);
#ifdef BB_NO_SDL
    if (r>0) fifo_mix_pump(handle);
#endif
    return r;
}
typedef struct { int32_t handle; const void *data; } OutputParam;
static ABI int32_t audio_outputs(const OutputParam *params, uint32_t count) {
    if (!params) return ERR_INVALID_POINTER;
    if (!count || count>PORTS) return ERR_PORT_FULL;
    int32_t result=0;
    /* One period per call for all ports (FMOD feeds main and BGM together): pacing every
       port would halve the rate and starve both. */
    for (uint32_t i=0;i<count;++i) { int32_t r=output_port(params[i].handle,params[i].data,i==0); if (r<0) return r; result=r; }
#ifdef BB_NO_SDL
    if (result>0) fifo_mix_pump(-1);
#endif
    return result;
}
static ABI int32_t audio_volume(int32_t handle, int32_t flags, const int32_t *volume) {
    int32_t error=0;
    pthread_mutex_lock(&table_lock);
    Port *p=port_of(handle,&error);
    pthread_mutex_unlock(&table_lock);
    if (!p) return error;
    if (!volume) return ERR_INVALID_POINTER;
    pthread_mutex_lock(&p->lock);
    for (int c=0;c<8;++c) if (flags & (1<<c)) {
        if (volume[c]<0 || volume[c]>VOLUME_0DB) { pthread_mutex_unlock(&p->lock); return ERR_INVALID_VOLUME; }
        p->volume[c]=volume[c];
    }
    pthread_mutex_unlock(&p->lock);
    return 0;
}
static ABI int32_t audio_state(int32_t handle, PortState *state) {
    int32_t error=0;
    pthread_mutex_lock(&table_lock);
    Port *p=port_of(handle,&error);
    pthread_mutex_unlock(&table_lock);
    if (!p) return error;
    if (!state) return ERR_INVALID_POINTER;
    memset(state,0,sizeof(*state));
    switch (p->type) {
    case 2: case 3: state->output=0x40; state->channel=1; break;          /* headphone */
    case 4: state->output=0x04; state->channel=1; state->volume=127; break; /* pad speaker */
    default: state->output=0x01; state->channel=(uint8_t)(p->channels>2 ? 2 : p->channels); break;
    }
    return 0;
}
static ABI int32_t audio_last_time(int32_t handle, uint64_t *time) {
    int32_t error=0;
    pthread_mutex_lock(&table_lock);
    Port *p=port_of(handle,&error);
    pthread_mutex_unlock(&table_lock);
    if (!p) return error;
    if (!time) return ERR_INVALID_POINTER;
    *time=p->last_output_us; return 0;
}

/* libSceAudio3d: DIVA X HD feeds BGM through Audio3d ports. The Android AOT
 * target has its own binding in port/runtime/hle_audio_divax.cpp; bb-probe needs
 * the same minimal contract. Returning success with a valid handle and positive
 * frame counts keeps the game's audio stream state machine advancing. */
static int32_t a3d_out_handle = 1;
static int32_t a3d_port_handle = 1;
static ABI int32_t a3d_initialize(void) { return 0; }
static ABI int32_t a3d_terminate(void) { return 0; }
static ABI int32_t a3d_port_open(const void *user, const void *params, int32_t *out) {
    (void)user; (void)params;
    if (out) *out = a3d_port_handle;
    return 0;
}
static ABI int32_t a3d_port_close(int32_t port) { (void)port; return 0; }
static ABI int32_t a3d_port_advance(int32_t port) { (void)port; return 0; }
static ABI int32_t a3d_port_push(int32_t port, const void *buf) { (void)port; (void)buf; return 0; }
static ABI int32_t a3d_object_reserve(const void *param, int32_t *out) {
    (void)param; if (out) *out = 1; return 0;
}
static ABI int32_t a3d_object_set_attrs(int32_t obj, const void *attrs) { (void)obj; (void)attrs; return 0; }
static ABI int32_t a3d_bed_write(int32_t port, uint32_t ch, uint32_t format,
                                  const void *buf, uint32_t frames, uint32_t flags) {
    (void)port; (void)ch; (void)format; (void)buf; (void)flags;
    return (int32_t)frames; /* frames consumed */
}
static ABI int32_t a3d_audioout_open(int32_t *out, const void *param) {
    (void)param; if (out) *out = a3d_out_handle; return 0;
}
static ABI int32_t a3d_audioout_close(int32_t handle) { (void)handle; return 0; }
/* (handle, buffer): the buffer's first u32 is the frame count. */
static ABI int32_t a3d_audioout_output(int32_t handle, const void *buf) {
    (void)handle;
    if (!buf) return 0;
    uint32_t frames = 0;
    memcpy(&frames, buf, sizeof(frames));
    return (int32_t)frames;
}

static const RuntimeExport exports[]={
    {"sceAudioOutInit",audio_init}, {"sceAudioOutOpen",audio_open}, {"sceAudioOutClose",audio_close},
    {"sceAudioOutOutput",audio_output}, {"sceAudioOutOutputs",audio_outputs},
    {"sceAudioOutSetVolume",audio_volume}, {"sceAudioOutGetPortState",audio_state},
    {"sceAudioOutGetLastOutputTime",audio_last_time},
    {"sceAudio3dInitialize",a3d_initialize}, {"sceAudio3dTerminate",a3d_terminate},
    {"sceAudio3dPortOpen",a3d_port_open}, {"sceAudio3dPortClose",a3d_port_close},
    {"sceAudio3dPortAdvance",a3d_port_advance}, {"sceAudio3dPortPush",a3d_port_push},
    {"sceAudio3dObjectReserve",a3d_object_reserve},
    {"sceAudio3dObjectSetAttributes",a3d_object_set_attrs},
    {"sceAudio3dBedWrite",a3d_bed_write},
    {"sceAudio3dAudioOutOpen",a3d_audioout_open}, {"sceAudio3dAudioOutClose",a3d_audioout_close},
    {"sceAudio3dAudioOutOutput",a3d_audioout_output},
};
uintptr_t runtime_audio_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
void runtime_audio_report(void) { printf("Runtime: audio ports opened=%zu, buffers output=%zu\n",ports_opened,buffers_out); }
