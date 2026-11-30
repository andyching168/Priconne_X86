// SPDX-License-Identifier: MIT
// M5b: OpenSL ES audio backend over libnx audout for CRIWARE (libcri_ware_unity.so) on Nintendo Switch.
// Uses a 32 KiB PCM ring buffer + 20.000 ms (3840-byte = 960 stereo int16 frames, exact multiple of
// Horizon's 240-sample/5ms audio tick) AudioOutBuffer slots with 4 buffers in flight so playback runs
// at exact 1.0x speed with zero underruns or tick-boundary crackle.

#include "bionic.h"
#include "so_loader.h"

#include <switch.h>

#include <malloc.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t SLresult;
#define SL_RESULT_SUCCESS 0
#define SL_PLAYSTATE_STOPPED 1
#define SL_PLAYSTATE_PAUSED  2
#define SL_PLAYSTATE_PLAYING 3

// Unique IID tokens
static int g_iid_engine, g_iid_play, g_iid_volume, g_iid_bufq, g_iid_and_sbufq,
           g_iid_and_cfg, g_iid_record, g_iid_agc, g_iid_ns, g_iid_aec;

const void* sles_SL_IID_ENGINE = &g_iid_engine;
const void* sles_SL_IID_PLAY = &g_iid_play;
const void* sles_SL_IID_VOLUME = &g_iid_volume;
const void* sles_SL_IID_BUFFERQUEUE = &g_iid_bufq;
const void* sles_SL_IID_ANDROIDSIMPLEBUFFERQUEUE = &g_iid_and_sbufq;
const void* sles_SL_IID_ANDROIDCONFIGURATION = &g_iid_and_cfg;
const void* sles_SL_IID_RECORD = &g_iid_record;
const void* sles_SL_IID_ANDROIDAUTOMATICGAINCONTROL = &g_iid_agc;
const void* sles_SL_IID_ANDROIDNOISESUPPRESSION = &g_iid_ns;
const void* sles_SL_IID_ANDROIDACOUSTICECHOCANCELLATION = &g_iid_aec;

// ---- PCM format & ring state ----

#define AUDOUT_SLOTS        4
#define AUDOUT_ALIGN        0x1000u
// 960 stereo int16 frames = 3840 bytes = exact 20.000 ms at 48000 Hz (4 * 240-sample Horizon ticks)
#define AUDOUT_CHUNK_BYTES  3840u
#define PCM_RING_SIZE       32768u
#define PCM_RING_TARGET     8192u

typedef void (*BqCallback)(void* caller, void* ctx);

typedef struct {
    void* pLocator;
    void* pFormat;
} SLDataSource_;

typedef struct {
    uint32_t formatType;
    uint32_t numChannels;
    uint32_t samplesPerSec;
    uint32_t bitsPerSample;
    uint32_t containerSize;
    uint32_t channelMask;
    uint32_t endianness;
    uint32_t representation;
} SLDataFormat_PCM_Ex_;

#define SL_DATAFORMAT_PCM            0x00000002u
#define SL_ANDROID_DATAFORMAT_PCM_EX 0x80000004u
#define SL_ANDROID_PCM_REP_FLOAT     0x00000003u

typedef struct {
    AudioOutBuffer buf;
    void*          mem;
    bool           in_flight;
} AudSlot;

static Mutex      g_aud_lock;
static CondVar    g_ring_cv;
static bool       g_aud_ready = false;
static bool       g_threads_started = false;
static Thread     g_pump_thread;
static Thread     g_feeder_thread;

static AudSlot    g_slots[AUDOUT_SLOTS];
static uint8_t    g_pcm_ring[PCM_RING_SIZE];
static uint32_t   g_ring_r = 0;
static uint32_t   g_ring_w = 0;
static uint32_t   g_ring_avail = 0;

static uint32_t   g_played_chunks = 0;
static uint32_t   g_enq_count = 0;
static uint32_t   g_play_state = SL_PLAYSTATE_STOPPED;
static BqCallback g_bq_cb = NULL;
static void*      g_bq_ctx = NULL;
static void*      g_bq_iface_ptr = NULL;

static uint32_t   g_src_channels = 2;
static uint32_t   g_src_rate = 48000;
static uint32_t   g_src_bits = 16;
static bool       g_src_float = false;
static uint32_t   g_dst_rate = 48000;

static inline int16_t f32_to_s16(float v) {
    if (v > 1.0f) v = 1.0f;
    else if (v < -1.0f) v = -1.0f;
    return (int16_t)(v * 32767.0f);
}

static size_t convert_pcm_to_s16_stereo_48k(const void* src, uint32_t src_bytes, int16_t* dst, size_t dst_cap_frames) {
    uint32_t ch = g_src_channels ? g_src_channels : 2;
    uint32_t bps = g_src_float ? 4u : (g_src_bits == 32 ? 4u : 2u);
    size_t in_frames = src_bytes / (ch * bps);
    if (in_frames == 0) return 0;

    uint32_t sr = g_src_rate ? g_src_rate : 48000;
    uint32_t dr = g_dst_rate ? g_dst_rate : 48000;

    if (sr == dr) {
        size_t n = in_frames < dst_cap_frames ? in_frames : dst_cap_frames;
        if (g_src_float) {
            const float* f = (const float*)src;
            for (size_t i = 0; i < n; i++) {
                int16_t l = f32_to_s16(f[i * ch]);
                int16_t r = (ch >= 2) ? f32_to_s16(f[i * ch + 1]) : l;
                dst[i * 2] = l;
                dst[i * 2 + 1] = r;
            }
        } else if (bps == 4) {
            const int32_t* s = (const int32_t*)src;
            for (size_t i = 0; i < n; i++) {
                int16_t l = (int16_t)(s[i * ch] >> 16);
                int16_t r = (ch >= 2) ? (int16_t)(s[i * ch + 1] >> 16) : l;
                dst[i * 2] = l;
                dst[i * 2 + 1] = r;
            }
        } else if (ch == 2) {
            memcpy(dst, src, n * 4);
        } else {
            const int16_t* s = (const int16_t*)src;
            for (size_t i = 0; i < n; i++) {
                int16_t l = s[i * ch];
                int16_t r = (ch >= 2) ? s[i * ch + 1] : l;
                dst[i * 2] = l;
                dst[i * 2 + 1] = r;
            }
        }
        return n;
    }

    size_t out_frames = (size_t)(((uint64_t)in_frames * dr + sr / 2) / sr);
    if (out_frames > dst_cap_frames) out_frames = dst_cap_frames;
    double step = (double)sr / (double)dr;
    for (size_t o = 0; o < out_frames; o++) {
        double pos = o * step;
        size_t idx = (size_t)pos;
        double frac = pos - (double)idx;
        size_t idx1 = (idx + 1 < in_frames) ? (idx + 1) : (in_frames - 1);
        float l0, r0, l1, r1;
        if (g_src_float) {
            const float* f = (const float*)src;
            l0 = f[idx * ch];  r0 = (ch >= 2) ? f[idx * ch + 1] : l0;
            l1 = f[idx1 * ch]; r1 = (ch >= 2) ? f[idx1 * ch + 1] : l1;
            dst[o * 2]     = f32_to_s16((float)(l0 + (l1 - l0) * frac));
            dst[o * 2 + 1] = f32_to_s16((float)(r0 + (r1 - r0) * frac));
        } else {
            const int16_t* s = (const int16_t*)src;
            l0 = (float)s[idx * ch];  r0 = (ch >= 2) ? (float)s[idx * ch + 1] : l0;
            l1 = (float)s[idx1 * ch]; r1 = (ch >= 2) ? (float)s[idx1 * ch + 1] : l1;
            dst[o * 2]     = (int16_t)(l0 + (l1 - l0) * frac);
            dst[o * 2 + 1] = (int16_t)(r0 + (r1 - r0) * frac);
        }
    }
    return out_frames;
}

static void ring_push_locked(const uint8_t* data, uint32_t len) {
    uint32_t space = PCM_RING_SIZE - g_ring_avail;
    if (len > space) len = space;
    uint32_t first = PCM_RING_SIZE - g_ring_w;
    if (first > len) first = len;
    memcpy(g_pcm_ring + g_ring_w, data, first);
    if (len > first) memcpy(g_pcm_ring, data + first, len - first);
    g_ring_w = (g_ring_w + len) % PCM_RING_SIZE;
    g_ring_avail += len;
}

static void ring_pop_locked(uint8_t* out, uint32_t len) {
    uint32_t first = PCM_RING_SIZE - g_ring_r;
    if (first > len) first = len;
    memcpy(out, g_pcm_ring + g_ring_r, first);
    if (len > first) memcpy(out + first, g_pcm_ring, len - first);
    g_ring_r = (g_ring_r + len) % PCM_RING_SIZE;
    g_ring_avail -= len;
}

// Invokes CRIWARE's OpenSL ES buffer-queue callback off-thread to keep the PCM ring topped up.
static void cb_feeder_thread(void* arg) {
    (void)arg;
    bionic_thread_attach();
    for (;;) {
        mutexLock(&g_aud_lock);
        while (!g_bq_cb || !g_bq_iface_ptr || g_play_state != SL_PLAYSTATE_PLAYING ||
               g_ring_avail >= PCM_RING_TARGET) {
            condvarWaitTimeout(&g_ring_cv, &g_aud_lock, 20 * 1000 * 1000ULL);
        }
        BqCallback cb = g_bq_cb;
        void* ctx = g_bq_ctx;
        void* iface = g_bq_iface_ptr;
        uint32_t before = g_enq_count;
        mutexUnlock(&g_aud_lock);

        cb(iface, ctx);

        mutexLock(&g_aud_lock);
        bool progressed = (g_enq_count != before);
        mutexUnlock(&g_aud_lock);
        if (!progressed) svcSleepThread(2 * 1000 * 1000LL);
    }
}

// Submits fixed 3840-byte (20.000 ms) aligned AudioOutBuffers to Horizon audout.
static void audout_pump_thread(void* arg) {
    (void)arg;
    for (;;) {
        // Find a free slot; if all 4 are in flight, wait for Horizon audout to release one.
        int slot_idx = -1;
        for (int i = 0; i < AUDOUT_SLOTS; i++) {
            if (!g_slots[i].in_flight) {
                slot_idx = i;
                break;
            }
        }
        if (slot_idx < 0) {
            AudioOutBuffer* released = NULL;
            u32 count = 0;
            Result rc = audoutWaitPlayFinish(&released, &count, UINT64_MAX);
            if (R_SUCCEEDED(rc) && released && count > 0) {
                for (u32 k = 0; k < count; k++) {
                    AudioOutBuffer* cur = released;
                    if (!cur) break;
                    released = cur->next;
                    for (int i = 0; i < AUDOUT_SLOTS; i++) {
                        if (&g_slots[i].buf == cur) {
                            g_slots[i].in_flight = false;
                            g_played_chunks++;
                            if (slot_idx < 0) slot_idx = i;
                            break;
                        }
                    }
                }
            } else {
                svcSleepThread(5 * 1000 * 1000LL);
                continue;
            }
        }
        if (slot_idx < 0) continue;

        AudSlot* s = &g_slots[slot_idx];
        mutexLock(&g_aud_lock);
        while (g_ring_avail < AUDOUT_CHUNK_BYTES) {
            condvarWakeAll(&g_ring_cv);
            condvarWaitTimeout(&g_ring_cv, &g_aud_lock, 10 * 1000 * 1000ULL);
        }
        ring_pop_locked((uint8_t*)s->mem, AUDOUT_CHUNK_BYTES);
        condvarWakeAll(&g_ring_cv);
        mutexUnlock(&g_aud_lock);

        memset((uint8_t*)s->mem + AUDOUT_CHUNK_BYTES, 0, AUDOUT_ALIGN - AUDOUT_CHUNK_BYTES);
        s->buf.next = NULL;
        s->buf.buffer = s->mem;
        s->buf.buffer_size = AUDOUT_ALIGN;
        s->buf.data_size = AUDOUT_CHUNK_BYTES;
        s->buf.data_offset = 0;
        s->in_flight = true;

        Result rc = audoutAppendAudioOutBuffer(&s->buf);
        if (R_FAILED(rc)) {
            s->in_flight = false;
            svcSleepThread(5 * 1000 * 1000LL);
        }
    }
}

static void audout_ensure_init(void) {
    if (g_aud_ready) return;
    Result rc = audoutInitialize();
    if (R_SUCCEEDED(rc)) rc = audoutStartAudioOut();
    if (R_SUCCEEDED(rc)) {
        for (int i = 0; i < AUDOUT_SLOTS; i++) {
            g_slots[i].mem = memalign(AUDOUT_ALIGN, AUDOUT_ALIGN);
            if (g_slots[i].mem) memset(g_slots[i].mem, 0, AUDOUT_ALIGN);
            g_slots[i].in_flight = false;
        }
        g_aud_ready = true;
        g_dst_rate = audoutGetSampleRate();
        printf("m5-audio: libnx audout started (%u Hz, %u ch, 20ms x %u ring)\n",
               g_dst_rate, audoutGetChannelCount(), AUDOUT_SLOTS);
        fflush(stdout);
        if (!g_threads_started) {
            if (R_SUCCEEDED(threadCreate(&g_pump_thread, audout_pump_thread, NULL, NULL, 64 * 1024, 0x2C, -2)) &&
                R_SUCCEEDED(threadStart(&g_pump_thread)) &&
                R_SUCCEEDED(threadCreate(&g_feeder_thread, cb_feeder_thread, NULL, NULL, 256 * 1024, 0x2C, -2)) &&
                R_SUCCEEDED(threadStart(&g_feeder_thread))) {
                g_threads_started = true;
            }
        }
    } else {
        printf("m5-audio: audout init failed (0x%x), running silent\n", rc);
        fflush(stdout);
    }
}

// ---- SLAndroidSimpleBufferQueueItf ----

typedef struct {
    uint32_t count;
    uint32_t index;
} BqState;

static SLresult bq_Enqueue(void* self, const void* pBuffer, uint32_t size) {
    (void)self;
    if (!pBuffer || size == 0) return SL_RESULT_SUCCESS;
    audout_ensure_init();
    if (!g_aud_ready) return SL_RESULT_SUCCESS;

    int16_t tmp[2048]; // up to 1024 stereo frames (4096 bytes) per enqueue
    size_t out_frames = convert_pcm_to_s16_stereo_48k(pBuffer, size, tmp, sizeof(tmp) / 4);
    uint32_t out_bytes = (uint32_t)(out_frames * 4);

    mutexLock(&g_aud_lock);
    ring_push_locked((const uint8_t*)tmp, out_bytes);
    g_enq_count++;
    condvarWakeAll(&g_ring_cv);
    mutexUnlock(&g_aud_lock);
    return SL_RESULT_SUCCESS;
}

static SLresult bq_Clear(void* self) {
    (void)self;
    mutexLock(&g_aud_lock);
    g_ring_r = g_ring_w = g_ring_avail = 0;
    mutexUnlock(&g_aud_lock);
    return SL_RESULT_SUCCESS;
}

static SLresult bq_GetState(void* self, BqState* pState) {
    (void)self;
    if (pState) {
        mutexLock(&g_aud_lock);
        pState->count = (g_ring_avail + 1023) / 1024;
        pState->index = g_enq_count;
        mutexUnlock(&g_aud_lock);
    }
    return SL_RESULT_SUCCESS;
}

static SLresult bq_RegisterCallback(void* self, BqCallback cb, void* ctx) {
    mutexLock(&g_aud_lock);
    g_bq_iface_ptr = self;
    g_bq_cb = cb;
    g_bq_ctx = ctx;
    condvarWakeAll(&g_ring_cv);
    mutexUnlock(&g_aud_lock);
    return SL_RESULT_SUCCESS;
}

// ---- SLPlayItf ----

static SLresult play_SetPlayState(void* self, uint32_t state) {
    (void)self;
    mutexLock(&g_aud_lock);
    g_play_state = state;
    condvarWakeAll(&g_ring_cv);
    mutexUnlock(&g_aud_lock);
    if (state == SL_PLAYSTATE_PLAYING) audout_ensure_init();
    return SL_RESULT_SUCCESS;
}

static SLresult play_GetPlayState(void* self, uint32_t* pState) {
    (void)self;
    if (pState) *pState = g_play_state;
    return SL_RESULT_SUCCESS;
}

static SLresult play_GetPosition(void* self, uint32_t* pMsec) {
    (void)self;
    if (pMsec) *pMsec = g_played_chunks * 20;
    return SL_RESULT_SUCCESS;
}

// ---- Generic / Object / Engine vtables ----

static SLresult sl_ok(void) { return SL_RESULT_SUCCESS; }
static void sl_void(void) {}

static void* g_generic_vtable[32];
static void* g_generic_iface = g_generic_vtable;

static void* g_bq_vtable[8];
static void* g_bq_iface = g_bq_vtable;

static void* g_play_vtable[16];
static void* g_play_iface = g_play_vtable;

static void* g_object_vtable[16];
static void* g_object_iface = g_object_vtable;

static void* g_engine_vtable[16];
static void* g_engine_iface = g_engine_vtable;

static SLresult obj_GetState(void* self, uint32_t* pState) {
    (void)self;
    if (pState) *pState = 3; // SL_OBJECT_STATE_REALIZED
    return SL_RESULT_SUCCESS;
}

static SLresult obj_GetInterface_dispatch(void* self, const void* iid, void* pInterface) {
    (void)self;
    if (pInterface) {
        if (iid == sles_SL_IID_ENGINE) {
            *(void**)pInterface = &g_engine_iface;
        } else if (iid == sles_SL_IID_ANDROIDSIMPLEBUFFERQUEUE || iid == sles_SL_IID_BUFFERQUEUE) {
            *(void**)pInterface = &g_bq_iface;
        } else if (iid == sles_SL_IID_PLAY) {
            *(void**)pInterface = &g_play_iface;
        } else {
            *(void**)pInterface = &g_generic_iface;
        }
    }
    return SL_RESULT_SUCCESS;
}

static SLresult eng_CreateAudioPlayer(void* self, void** pPlayer, void* src, void* snk,
                                      uint32_t n, const void* ids, const void* req) {
    (void)self; (void)snk; (void)n; (void)ids; (void)req;
    if (src) {
        const SLDataSource_* ds = (const SLDataSource_*)src;
        if (ds->pFormat) {
            const SLDataFormat_PCM_Ex_* fmt = (const SLDataFormat_PCM_Ex_*)ds->pFormat;
            uint32_t rep = (fmt->formatType == SL_ANDROID_DATAFORMAT_PCM_EX) ? fmt->representation : 0;
            printf("m5-audio: CreateAudioPlayer fmt=0x%x ch=%u rate=%u mHz bits=%u container=%u rep=%u\n",
                   fmt->formatType, fmt->numChannels, fmt->samplesPerSec,
                   fmt->bitsPerSample, fmt->containerSize, rep);
            fflush(stdout);
            if (fmt->formatType == SL_DATAFORMAT_PCM || fmt->formatType == SL_ANDROID_DATAFORMAT_PCM_EX) {
                if (fmt->numChannels >= 1 && fmt->numChannels <= 8) g_src_channels = fmt->numChannels;
                if (fmt->samplesPerSec >= 8000000) g_src_rate = fmt->samplesPerSec / 1000;
                else if (fmt->samplesPerSec >= 8000 && fmt->samplesPerSec <= 192000) g_src_rate = fmt->samplesPerSec;
                if (fmt->bitsPerSample == 16 || fmt->bitsPerSample == 32) g_src_bits = fmt->bitsPerSample;
                g_src_float = (fmt->formatType == SL_ANDROID_DATAFORMAT_PCM_EX && rep == SL_ANDROID_PCM_REP_FLOAT);
            }
        }
    }
    audout_ensure_init();
    if (pPlayer) *pPlayer = &g_object_iface;
    return SL_RESULT_SUCCESS;
}

static SLresult eng_CreateOutputMix(void* self, void** pMix, uint32_t n, const void* ids, const void* req) {
    (void)self; (void)n; (void)ids; (void)req;
    if (pMix) *pMix = &g_object_iface;
    return SL_RESULT_SUCCESS;
}

static SLresult eng_CreateAudioRecorder(void* self, void** pRec, void* src, void* snk,
                                        uint32_t n, const void* ids, const void* req) {
    (void)self; (void)src; (void)snk; (void)n; (void)ids; (void)req;
    if (pRec) *pRec = &g_object_iface;
    return SL_RESULT_SUCCESS;
}

static void sles_init_tables(void) {
    static int inited = 0;
    if (inited) return;
    inited = 1;
    mutexInit(&g_aud_lock);
    condvarInit(&g_ring_cv);

    for (int i = 0; i < 32; i++) g_generic_vtable[i] = (void*)sl_ok;
    for (int i = 0; i < 8; i++)  g_bq_vtable[i] = (void*)sl_ok;
    for (int i = 0; i < 16; i++) g_play_vtable[i] = (void*)sl_ok;
    for (int i = 0; i < 16; i++) g_object_vtable[i] = (void*)sl_ok;
    for (int i = 0; i < 16; i++) g_engine_vtable[i] = (void*)sl_ok;

    g_bq_vtable[0] = (void*)bq_Enqueue;
    g_bq_vtable[1] = (void*)bq_Clear;
    g_bq_vtable[2] = (void*)bq_GetState;
    g_bq_vtable[3] = (void*)bq_RegisterCallback;

    g_play_vtable[0] = (void*)play_SetPlayState;
    g_play_vtable[1] = (void*)play_GetPlayState;
    g_play_vtable[3] = (void*)play_GetPosition;

    g_object_vtable[2] = (void*)obj_GetState;
    g_object_vtable[3] = (void*)obj_GetInterface_dispatch;
    g_object_vtable[10] = (void*)sl_void;

    g_engine_vtable[2] = (void*)eng_CreateAudioPlayer;
    g_engine_vtable[3] = (void*)eng_CreateAudioRecorder;
    g_engine_vtable[7] = (void*)eng_CreateOutputMix;
}

static SLresult sles_slCreateEngine(void** pEngine, uint32_t numOpts, const void* opts,
                                    uint32_t numIfs, const void* ids, const void* req) {
    (void)numOpts; (void)opts; (void)numIfs; (void)ids; (void)req;
    sles_init_tables();
    if (pEngine) *pEngine = &g_object_iface;
    return SL_RESULT_SUCCESS;
}

static const SoSymbol g_sles_symbols[] = {
    { "slCreateEngine", (void*)sles_slCreateEngine },
    { "SL_IID_ENGINE", (void*)&sles_SL_IID_ENGINE },
    { "SL_IID_PLAY", (void*)&sles_SL_IID_PLAY },
    { "SL_IID_VOLUME", (void*)&sles_SL_IID_VOLUME },
    { "SL_IID_BUFFERQUEUE", (void*)&sles_SL_IID_BUFFERQUEUE },
    { "SL_IID_ANDROIDSIMPLEBUFFERQUEUE", (void*)&sles_SL_IID_ANDROIDSIMPLEBUFFERQUEUE },
    { "SL_IID_ANDROIDCONFIGURATION", (void*)&sles_SL_IID_ANDROIDCONFIGURATION },
    { "SL_IID_RECORD", (void*)&sles_SL_IID_RECORD },
    { "SL_IID_ANDROIDAUTOMATICGAINCONTROL", (void*)&sles_SL_IID_ANDROIDAUTOMATICGAINCONTROL },
    { "SL_IID_ANDROIDNOISESUPPRESSION", (void*)&sles_SL_IID_ANDROIDNOISESUPPRESSION },
    { "SL_IID_ANDROIDACOUSTICECHOCANCELLATION", (void*)&sles_SL_IID_ANDROIDACOUSTICECHOCANCELLATION },
};

const SoSymbol* sles_stub_symbols(size_t* count) {
    sles_init_tables();
    if (count) *count = sizeof(g_sles_symbols) / sizeof(g_sles_symbols[0]);
    return g_sles_symbols;
}
