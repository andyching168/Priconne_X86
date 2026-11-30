// SPDX-License-Identifier: MIT
// Minimal OpenSL ES null-sink stub for M4 (satisfies libcri_ware_unity.so until M5 audout backend).

#include "so_loader.h"
#include <stdint.h>
#include <string.h>

typedef uint32_t SLresult;
#define SL_RESULT_SUCCESS 0

// Dummy IID structs (each unique non-NULL pointer)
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

static SLresult sl_ok(void) { return SL_RESULT_SUCCESS; }
static void sl_void(void) {}

// Generic interface vtable with 32 slots all returning SL_RESULT_SUCCESS
static void* g_generic_vtable[32];
static void* g_generic_iface = g_generic_vtable;

// SLObjectItf vtable: slot 0=Realize, 1=Resume, 2=GetState, 3=GetInterface, ..., 10=Destroy
static SLresult obj_GetInterface(void* self, const void* iid, void* pInterface) {
    (void)self;
    (void)iid;
    if (pInterface) *(void**)pInterface = &g_generic_iface;
    return SL_RESULT_SUCCESS;
}

static SLresult obj_GetState(void* self, uint32_t* pState) {
    (void)self;
    if (pState) *pState = 3; // SL_OBJECT_STATE_REALIZED
    return SL_RESULT_SUCCESS;
}

static void* g_object_vtable[16];
static void* g_object_iface = g_object_vtable;

// SLEngineItf vtable:
//   0: CreateLEDDevice, 1: CreateVibraDevice, 2: CreateAudioPlayer, 3: CreateAudioRecorder,
//   4: CreateMidiPlayer, 5: CreateListener, 6: Create3DGroup, 7: CreateOutputMix, ...
static SLresult eng_CreateAudioPlayer(void* self, void** pPlayer, void* src, void* snk,
                                      uint32_t n, const void* ids, const void* req) {
    (void)self; (void)src; (void)snk; (void)n; (void)ids; (void)req;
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

static void* g_engine_vtable[16];
static void* g_engine_iface = g_engine_vtable;

static SLresult obj_GetInterface_dispatch(void* self, const void* iid, void* pInterface) {
    (void)self;
    if (pInterface) {
        if (iid == sles_SL_IID_ENGINE) {
            *(void**)pInterface = &g_engine_iface;
        } else {
            *(void**)pInterface = &g_generic_iface;
        }
    }
    return SL_RESULT_SUCCESS;
}

static void sles_init_tables(void) {
    static int inited = 0;
    if (inited) return;
    inited = 1;
    for (int i = 0; i < 32; i++) g_generic_vtable[i] = (void*)sl_ok;
    for (int i = 0; i < 16; i++) g_object_vtable[i] = (void*)sl_ok;
    for (int i = 0; i < 16; i++) g_engine_vtable[i] = (void*)sl_ok;

    g_object_vtable[2] = (void*)obj_GetState;
    g_object_vtable[3] = (void*)obj_GetInterface_dispatch;
    g_object_vtable[10] = (void*)sl_void; // Destroy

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
