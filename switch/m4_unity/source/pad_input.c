// SPDX-License-Identifier: MIT
// See pad_input.h. Everything the controller does reaches the game as touch pointer 0 or an Android key, the same
// way main.c forwards the touch screen; the real touch screen always wins over the controller's pointer.
#include "pad_input.h"

#include <math.h>

#include "jni_fake.h"
#include "webview_qr.h"

enum { DISPLAY_W = 1280, DISPLAY_H = 720 };
enum { ACTION_DOWN = 0, ACTION_UP = 1, ACTION_MOVE = 2 };
enum { KEYCODE_BACK = 4 };

static void (*g_log)(const char* fmt, ...);
#define PLOG(...) do { if (g_log) g_log(__VA_ARGS__); } while (0)

// ---- the one pointer the controller drives ----
typedef enum { OWNER_NONE, OWNER_HOLD, OWNER_SWIPE, OWNER_TAP } Owner;
static Owner    g_owner;
static float    g_px, g_py;           // where the pointer is down
static uint64_t g_tap_t;              // OWNER_TAP: when it went down
static int      g_tap_frames;         // OWNER_TAP: frames since

static void pointer(int action, float x, float y, uint64_t now) {
    jni_fake_unity_inject_touch(action, 0, x, y, now);
}

static void release(uint64_t now) {
    if (g_owner != OWNER_NONE) pointer(ACTION_UP, g_px, g_py, now);
    g_owner = OWNER_NONE;
}

// ---- the drawn cursor ----
static float    g_cx = DISPLAY_W / 2, g_cy = DISPLAY_H / 2;
static bool     g_cursor_shown;
static uint64_t g_cursor_used;        // last time the cursor moved or A was used: it hides after a while
enum { CURSOR_IDLE_HIDE_MS = 10000 };

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// a stick as a direction (x right, y down) and a magnitude in 0..1 past the dead zone
static float stick(HidAnalogStickState s, float* dx, float* dy) {
    float x = s.x / (float)JOYSTICK_MAX, y = -s.y / (float)JOYSTICK_MAX;
    float m = sqrtf(x * x + y * y);
    const float dead = 0.18f;
    if (m < dead) return 0.0f;
    *dx = x / m;
    *dy = y / m;
    m = (m - dead) / (1.0f - dead);
    return m > 1.0f ? 1.0f : m;
}

// ---- battle buttons ----
typedef struct { const char* name; float x, y; } Target;
static const Target UB[5]   = {{"UB1", 320, 590}, {"UB2", 480, 590}, {"UB3", 640, 590}, {"UB4", 800, 590},
                               {"UB5", 960, 590}};
static const Target AUTO    = {"AUTO", 1218, 555};
static const Target SPEED   = {"speed", 1218, 654};
static const Target MENU    = {"MENU", 1200, 33};
static const Target SET     = {"SET", 1218, 457};

enum { QUEUE_MAX = 8, PROBE_FRESH_MS = 400, PROBE_TIMEOUT_MS = 600, TAP_HOLD_MS = 60 };
static const Target* g_queue[QUEUE_MAX];
static int      g_queued;
static bool     g_probe_pending;
static uint32_t g_probe_id;
static uint64_t g_probe_t;            // when the pending probe was asked for
static bool     g_battle;             // the last probe's answer
static uint64_t g_battle_t;           // when it came, 0 for never

static void enqueue(const Target* t) {
    if (g_queued < QUEUE_MAX) g_queue[g_queued++] = t;
}

static void pop(void) {
    for (int i = 1; i < g_queued; i++) g_queue[i - 1] = g_queue[i];
    g_queued--;
}

// one queued battle button per call, as a tap, once the frame says this is a battle
static void run_queue(uint64_t now) {
    if (!g_queued || g_owner != OWNER_NONE) return;
    if (g_probe_pending) {
        bool battle;
        if (overlay_probe_result(g_probe_id, &battle)) {
            g_probe_pending = false;
            g_battle = battle;
            g_battle_t = now;
        } else if (now - g_probe_t > PROBE_TIMEOUT_MS) {
            g_probe_pending = false; // no frame came (the game is hidden or the reader is unavailable)
            PLOG("pad: no frame to tell battle from, dropping %d button(s)\n", g_queued);
            g_queued = 0;
            return;
        } else {
            return;
        }
    }
    if (!g_battle_t || now - g_battle_t > PROBE_FRESH_MS) {
        g_probe_id = overlay_probe_request();
        g_probe_pending = true;
        g_probe_t = now;
        return;
    }
    if (!g_battle) {
        PLOG("pad: %s pressed outside a battle, ignored\n", g_queue[0]->name);
        g_queued = 0;
        return;
    }
    const Target* t = g_queue[0];
    pop();
    g_px = t->x;
    g_py = t->y;
    pointer(ACTION_DOWN, g_px, g_py, now);
    g_owner = OWNER_TAP;
    g_tap_t = now;
    g_tap_frames = 0;
}

// ---- + and - ----
static bool     g_combo;              // + and - were down together since both were last up
static uint64_t g_combo_t;            // when both went down
enum { QUIT_HOLD_MS = 1000 };

static uint64_t g_last_now;

void pad_input_init(void (*log)(const char* fmt, ...)) { g_log = log; }

bool pad_input_update(PadState* pad, bool touch_down, uint64_t now) {
    float dt = g_last_now ? (now - g_last_now) / 1000.0f : 0.0f;
    if (dt > 0.05f) dt = 0.05f;
    g_last_now = now;
    u64 held = padGetButtons(pad), down = padGetButtonsDown(pad), up = padGetButtonsUp(pad);

    // quit: + and - held together; each alone is a battle button, sent when it is let go
    bool plus = held & HidNpadButton_Plus, minus = held & HidNpadButton_Minus;
    if (plus && minus) {
        if (!g_combo) g_combo_t = now;
        g_combo = true;
        if (now - g_combo_t >= QUIT_HOLD_MS) {
            release(now);
            PLOG("pad: + and - held, quitting\n");
            return true;
        }
    }
    if (!g_combo) {
        if (up & HidNpadButton_Plus) enqueue(&MENU);
        if (up & HidNpadButton_Minus) enqueue(&SPEED);
    }
    if (!plus && !minus) g_combo = false;

    // B: Android Back, down and up with the button
    if (down & HidNpadButton_B) jni_fake_unity_inject_key(ACTION_DOWN, KEYCODE_BACK, 0);
    if (up & HidNpadButton_B) jni_fake_unity_inject_key(ACTION_UP, KEYCODE_BACK, 0);

    if (down & HidNpadButton_ZL) enqueue(&UB[0]);
    if (down & HidNpadButton_L) enqueue(&UB[1]);
    if (down & HidNpadButton_Y) enqueue(&UB[2]);
    if (down & HidNpadButton_R) enqueue(&UB[3]);
    if (down & HidNpadButton_ZR) enqueue(&UB[4]);
    if (down & HidNpadButton_X) enqueue(&AUTO);
    if (down & HidNpadButton_Up) enqueue(&SET);

    if (touch_down) { // the player's finger: the controller lets go and its cursor hides
        if (g_owner != OWNER_NONE) {
            // main.c's touch already took pointer 0 over; just forget ours
            g_owner = OWNER_NONE;
        }
        g_cursor_shown = false;
        overlay_cursor(false, g_cx, g_cy, false);
        return false;
    }

    // left stick: the cursor
    float dx = 0, dy = 0, m = stick(padGetStickPos(pad, 0), &dx, &dy);
    if (m > 0) {
        float speed = 120.0f + 1000.0f * m * m; // px/s: slow near the centre for aiming, fast at the rim
        g_cx = clampf(g_cx + dx * speed * dt, 0, DISPLAY_W - 1);
        g_cy = clampf(g_cy + dy * speed * dt, 0, DISPLAY_H - 1);
        g_cursor_shown = true;
        g_cursor_used = now;
    }

    // A: down / drag / up at the cursor
    if ((down & HidNpadButton_A) && g_owner == OWNER_NONE) {
        g_cursor_shown = true;
        g_px = g_cx;
        g_py = g_cy;
        pointer(ACTION_DOWN, g_px, g_py, now);
        g_owner = OWNER_HOLD;
        g_cursor_used = now;
    }
    if (g_owner == OWNER_HOLD) {
        if (!(held & HidNpadButton_A)) {
            release(now);
        } else if (g_px != g_cx || g_py != g_cy) {
            g_px = g_cx;
            g_py = g_cy;
            pointer(ACTION_MOVE, g_px, g_py, now);
        }
        g_cursor_used = now;
    }

    // right stick: a finger dragged against the stick, so the content moves the way it points
    float sx = 0, sy = 0, sm = stick(padGetStickPos(pad, 1), &sx, &sy);
    if (g_owner == OWNER_SWIPE) {
        if (sm == 0) {
            release(now);
        } else {
            float speed = 300.0f + 1500.0f * sm * sm;
            g_px = clampf(g_px - sx * speed * dt, 1, DISPLAY_W - 2);
            g_py = clampf(g_py - sy * speed * dt, 1, DISPLAY_H - 2);
            pointer(ACTION_MOVE, g_px, g_py, now);
        }
    } else if (sm > 0 && g_owner == OWNER_NONE) {
        g_px = g_cursor_shown ? g_cx : DISPLAY_W / 2;
        g_py = g_cursor_shown ? g_cy : DISPLAY_H / 2;
        pointer(ACTION_DOWN, g_px, g_py, now);
        g_owner = OWNER_SWIPE;
    }

    // a battle button's tap stays down two frames and TAP_HOLD_MS, so the game sees it in some frame
    if (g_owner == OWNER_TAP && ++g_tap_frames >= 2 && now - g_tap_t >= TAP_HOLD_MS) release(now);
    run_queue(now);

    if (g_cursor_shown && g_owner != OWNER_HOLD && now - g_cursor_used > CURSOR_IDLE_HIDE_MS) g_cursor_shown = false;
    overlay_cursor(g_cursor_shown, g_cx, g_cy, g_owner == OWNER_HOLD);
    return false;
}
