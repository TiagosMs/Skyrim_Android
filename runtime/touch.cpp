// On-screen touch controls: a virtual Xbox pad (left stick, A/B/X/Y,
// shoulders, Start/Back) that feeds the game's XInput input, drawn over
// each frame with D3D9 just before Present.
//
// Available on Android; on desktop enable with LB_TOUCH=1 (mouse clicks
// then act as touches for testing). Where available, the PC-only "Vertical
// Sync" item in Options > Video Settings becomes "Touch Controls" and shows
// or hides the overlay (vsync itself is then always on, see d3d9_bridge.cpp).
#include "d3d9_bridge.h"
#include <SDL2/SDL.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <strings.h>
#include <time.h>
#include <cmath>
#include <cstdio>
#include <string>

extern "C" void input_set_virtual(uint16_t buttons, int16_t lx, int16_t ly, int16_t rx, int16_t ry,
                                  uint8_t lt, uint8_t rt);
extern "C" int input_physical_active(void);
extern "C" void input_notify_touch(void);
extern "C" void input_set_controller_opts(int deadzone_pct, int invert_y, int rumble_on);
extern "C" void lockon_set_enabled(int on);
extern "C" int lockon_tick(float *out_sx, float *out_sy);

namespace {
// Layout in units of screen height, anchored to a corner (ax, ay in {0,1}).
struct Button { const char *name; uint16_t bit; float ax, ay, dx, dy, r; uint32_t color; };
const Button k_buttons[] = {
    {"A", 0x1000, 1, 1, -0.20f, -0.14f, 0.075f, 0xFF40C040},
    {"B", 0x2000, 1, 1, -0.08f, -0.27f, 0.075f, 0xFFE04040},
    {"X", 0x4000, 1, 1, -0.32f, -0.27f, 0.075f, 0xFF4080F0},
    {"Y", 0x8000, 1, 1, -0.20f, -0.40f, 0.075f, 0xFFF0D040},
    {"LB", 0x0100, 0, 0, 0.12f, 0.30f, 0.06f, 0xFFB0B0B0},
    {"RB", 0x0200, 1, 0, -0.12f, 0.30f, 0.06f, 0xFFB0B0B0},
    {"Back", 0x0020, 0, 0, 0.36f, 0.07f, 0.045f, 0xFFD0D0D0},
    {"Start", 0x0010, 1, 0, -0.36f, 0.07f, 0.045f, 0xFFFFFFFF},
};
const int NB = sizeof k_buttons / sizeof k_buttons[0];
const float STICK_X = 0.24f, STICK_Y = -0.26f, STICK_R = 0.17f; // from bottom-left
// Keyboard button, top-left: shows or hides the phone's keyboard. It stays
// on screen when the touch controls are switched off.
const Button k_kbd = {"Keyboard", 0, 0, 0, 0.08f, 0.07f, 0.045f, 0xFFE0E0E0};
const int KBD = 100;          // Finger::button value for the keyboard button

struct Finger { SDL_FingerID id; int button; bool stick; float x, y; bool used; };
Finger g_fingers[10];
float g_stick_x, g_stick_y;   // knob offset, -1..1
bool g_available, g_decided, g_seen, g_was_on;
bool g_touch_on = true;       // the player's choice, kept in <save>/touch.cfg
bool g_auto_hide_touch = true; // hide touch controls automatically while a physical gamepad is active
volatile int g_touch_menu_open = 0;
int g_fps_mode = 0;           // 0=off, 1=FPS, 2=FPS+ms, 3=DXVK full (handled via env in main.c)
int g_fps_corner = 0;         // 0=top-right, 1=top-left, 2=bottom-right, 3=bottom-left
float g_fps_val = 0.0f, g_ms_val = 0.0f;
uint16_t g_buttons;
float g_aspect = 16.f / 9.f;  // width / height of the screen

// The game's VSync option byte, which the menu toggles and the settings save.
const uint32_t G_VSYNC_OPTION = 0x9D0F3C;
// Aspect ratio: the setting (pcconfig "Widescreen") and the menu's copy of it.
// Its menu row is Skip Cutscenes now, so it stays at 3, "From Screen-Res"
// (0 = 4:3, the game's default, 1 = 16:9, 2 = 16:10).
const uint32_t G_ASPECT = 0x94C070, G_ASPECT_MENU = 0xAD7294, ASPECT_FROM_RES = 3;

bool available() {
    if (!g_decided) {
        g_decided = true;
#ifdef __ANDROID__
        g_available = true;
#else
        const char *e = getenv("LB_TOUCH");
        g_available = e && atoi(e);
#endif
    }
    return g_available;
}

bool enabled() {
    if (!available()) return false;
    // The game loads and resets its own VSync value; ours always wins, and only
    // the menu changes it (f_6C42C0 below).
#ifdef GAME_BATMAN
    M8(G_VSYNC_OPTION) = g_touch_on;
    M32(G_ASPECT_MENU) = ASPECT_FROM_RES;
#endif
    bool on = g_touch_on && !(g_auto_hide_touch && input_physical_active());
    if (g_was_on && !on) {
        // Switched off in the menu: release everything the overlay was holding.
        for (auto &g : g_fingers) g.used = false;
        g_stick_x = g_stick_y = 0;
        g_buttons = 0;
        input_set_virtual(0, 0, 0, 0, 0, 0, 0);
    }
    g_was_on = on;
    return on;
}

// Centre of a button in normalised screen coordinates (0..1 both axes).
void button_pos(const Button &b, float *x, float *y) {
    *x = b.ax + b.dx / g_aspect;
    *y = b.ay + b.dy;
}

void stick_pos(float *x, float *y) {
    *x = STICK_X / g_aspect;
    *y = 1 + STICK_Y;
}

int hit_button(float x, float y) {
    for (int i = 0; i < NB; i++) {
        float bx, by;
        button_pos(k_buttons[i], &bx, &by);
        float dx = (x - bx) * g_aspect, dy = y - by, r = k_buttons[i].r * 1.3f;
        if (dx * dx + dy * dy < r * r) return i;
    }
    return -1;
}

void update() {
    uint16_t b = 0;
    float sx = 0, sy = 0;
    for (auto &f : g_fingers) {
        if (!f.used) continue;
        if (f.stick) {
            float cx, cy;
            stick_pos(&cx, &cy);
            sx = (f.x - cx) * g_aspect / STICK_R;
            sy = (f.y - cy) / STICK_R;
            float l = std::sqrt(sx * sx + sy * sy);
            if (l > 1) { sx /= l; sy /= l; }
        } else {
            // a finger may slide between buttons
            if (f.button == KBD) continue;
            int h = hit_button(f.x, f.y);
            if (h >= 0) f.button = h;
            if (f.button >= 0) b |= k_buttons[f.button].bit;
        }
    }
    g_buttons = b;
    g_stick_x = sx;
    g_stick_y = sy;
    input_set_virtual(b, (int16_t)(sx * 32767), (int16_t)(-sy * 32767), 0, 0, 0, 0);
}
} // namespace

extern "C" int hud_screen_crosshair(void);
extern "C" void bridge_view_rect(float *x0, float *y0, float *x1, float *y1);
extern "C" int platform_text_input(int toggle);
extern "C" void input_set_combos(int on);

extern "C" void touch_cycle_fps_mode(void) {
    /* Cycle in-game D3D9 HUD cleanly: 0 (Off) -> 1 (FPS) -> 2 (FPS + ms) -> 0 */
    if (g_fps_mode >= 2) g_fps_mode = 0;
    else g_fps_mode++;
    LOG("hud: cycled FPS overlay mode -> %d", g_fps_mode);
}

extern "C" void touch_set_menu_open(int open) {
    __atomic_store_n(&g_touch_menu_open, open ? 1 : 0, __ATOMIC_RELEASE);
    if (open) {
        for (auto &f : g_fingers) f.used = false;
        g_stick_x = g_stick_y = 0;
        g_buttons = 0;
        input_set_virtual(0, 0, 0, 0, 0, 0, 0);
    }
}

extern "C" void touch_set_fps_overlay(int mode, int corner) {
    if (mode < 0) mode = 0;
    if (mode > 3) mode = 3;
    if (corner < 0) corner = 0;
    if (corner > 3) corner = 3;
    g_fps_mode = mode;
    g_fps_corner = corner;
}

extern "C" void touch_set_controls(int touch_on, int auto_hide) {
    g_touch_on = touch_on != 0;
    g_auto_hide_touch = auto_hide != 0;
}

extern "C" void touch_get_perf(float *fps, float *ms) {
    if (fps) *fps = g_fps_val;
    if (ms) *ms = g_ms_val;
}

extern "C" void touch_handle_event(const SDL_Event *e) {
    if (!available() || __atomic_load_n(&g_touch_menu_open, __ATOMIC_ACQUIRE)) return;
    bool on = enabled();
    float x, y;
    SDL_FingerID id;
    bool down = false, up = false;
    switch (e->type) {
    case SDL_FINGERDOWN: down = true; /* fallthrough */
    case SDL_FINGERMOTION:
        x = e->tfinger.x; y = e->tfinger.y; id = e->tfinger.fingerId; break;
    case SDL_FINGERUP:
        up = true; x = e->tfinger.x; y = e->tfinger.y; id = e->tfinger.fingerId; break;
#ifndef __ANDROID__
    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: {
        int w, h;
        SDL_GetWindowSize(SDL_GetWindowFromID(e->button.windowID), &w, &h);
        if (e->type == SDL_MOUSEMOTION && !(e->motion.state & SDL_BUTTON_LMASK)) return;
        x = (float)(e->type == SDL_MOUSEMOTION ? e->motion.x : e->button.x) / w;
        y = (float)(e->type == SDL_MOUSEMOTION ? e->motion.y : e->button.y) / h;
        id = 1;
        down = e->type == SDL_MOUSEBUTTONDOWN;
        up = e->type == SDL_MOUSEBUTTONUP;
        break;
    }
#endif
    default:
        return;
    }
    // window -> back buffer coordinates (the picture may be letterboxed)
    float vx0, vy0, vx1, vy1;
    bridge_view_rect(&vx0, &vy0, &vx1, &vy1);
    x = (x - vx0) / (vx1 - vx0);
    y = (y - vy0) / (vy1 - vy0);
    g_seen = true;
    if (down) { input_notify_touch(); on = enabled(); }
    Finger *f = nullptr;
    for (auto &g : g_fingers) if (g.used && g.id == id) f = &g;
    if (down && !f) {
        float kx, ky;
        button_pos(k_kbd, &kx, &ky);
        float dx = (x - kx) * g_aspect, dy = y - ky, r = k_kbd.r * 1.4f;
        bool kbd = dx * dx + dy * dy < r * r;
        if (!kbd && !on) return;
        for (auto &g : g_fingers) if (!g.used) { f = &g; break; }
        if (!f) return;
        f->used = true;
        f->id = id;
        if (kbd) {
            f->button = KBD;
            f->stick = false;
            platform_text_input(1);
            return;
        }
        f->button = hit_button(x, y);
        // anything on the left half that is not a button drives the stick
        f->stick = f->button < 0 && x < 0.5f;
    }
    if (!f) return;
    f->x = x;
    f->y = y;
    if (up) f->used = false;
    if (f->button != KBD && on) update();
}

// ---------------------------------------------------------------- drawing
namespace {
IDirect3DTexture9 *g_tex;       // soft-edged disc
IDirect3DTexture9 *g_font_tex;  // 128x16 crisp 5x7 glyph atlas for 1-quad/char FPS HUD

struct Vtx { float x, y, z, rhw; uint32_t color; float u, v; };

void make_texture(IDirect3DDevice9 *d) {
    const int N = 64;
    if (FAILED(d->CreateTexture(N, N, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_tex, nullptr))) return;
    D3DLOCKED_RECT lr;
    if (FAILED(g_tex->LockRect(0, &lr, nullptr, 0))) return;
    for (int y = 0; y < N; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < N; x++) {
            float dx = (x + 0.5f) / N * 2 - 1, dy = (y + 0.5f) / N * 2 - 1;
            float r = std::sqrt(dx * dx + dy * dy);
            // translucent fill with a brighter rim
            float a = r > 1 ? 0 : r > 0.86f ? 1 - (r - 0.86f) / 0.14f * 0.3f : 0.45f;
            if (r > 0.97f) a *= (1 - r) / 0.03f;
            row[x] = (uint32_t)(a * 255) << 24 | 0xFFFFFF;
        }
    }
    g_tex->UnlockRect(0);
}

void quad(Vtx *v, float cx, float cy, float rx, float ry, float w, float h, uint32_t color) {
    float x0 = (cx - rx / g_aspect) * w, x1 = (cx + rx / g_aspect) * w;
    float y0 = (cy - ry) * h, y1 = (cy + ry) * h;
    Vtx q[4] = {{x0, y0, 0, 1, color, 0, 0}, {x1, y0, 0, 1, color, 1, 0},
                {x0, y1, 0, 1, color, 0, 1}, {x1, y1, 0, 1, color, 1, 1}};
    v[0] = q[0]; v[1] = q[1]; v[2] = q[2];
    v[3] = q[2]; v[4] = q[1]; v[5] = q[3];
}
void quad(Vtx *v, float cx, float cy, float r, float w, float h, uint32_t color) { quad(v, cx, cy, r, r, w, h, color); }

// Flat solid-color pixel quad for crisp FPS counter badge & 5x7 bitmap digits.
void rect_px(Vtx *v, int &n, int max_n, float x0, float y0, float x1, float y1, uint32_t color) {
    if (n >= max_n) return;
    Vtx *dst = v + 6 * n++;
    Vtx q[4] = {{x0, y0, 0, 1, color, 0, 0}, {x1, y0, 0, 1, color, 0, 0},
                {x0, y1, 0, 1, color, 0, 0}, {x1, y1, 0, 1, color, 0, 0}};
    dst[0] = q[0]; dst[1] = q[1]; dst[2] = q[2];
    dst[3] = q[2]; dst[4] = q[1]; dst[5] = q[3];
}

// 5x7 pixel glyph rows (bit 4 = leftmost pixel) for FPS/frametime HUD.
const uint8_t *glyph_5x7(char c) {
    static const uint8_t g_digits[10][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // 0
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 1
        {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, // 2
        {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}, // 3
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // 4
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 5
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // 6
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 7
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // 8
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 9
    };
    static const uint8_t g_F[7] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10};
    static const uint8_t g_P[7] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10};
    static const uint8_t g_S[7] = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E};
    static const uint8_t g_M[7] = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11};
    static const uint8_t g_dot[7] = {0x00,0x00,0x00,0x00,0x00,0x06,0x06};
    if (c >= '0' && c <= '9') return g_digits[c - '0'];
    if (c == 'F') return g_F;
    if (c == 'P') return g_P;
    if (c == 'S') return g_S;
    if (c == 'M') return g_M;
    if (c == '.') return g_dot;
    return nullptr;
}

static int glyph_atlas_idx(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c == 'F') return 10;
    if (c == 'P') return 11;
    if (c == 'S') return 12;
    if (c == 'M') return 13;
    if (c == '.') return 14;
    return -1;
}

static void make_font_texture(IDirect3DDevice9 *d) {
    const int W = 128, H = 16; // 16 cells of 8x16 (5x7 glyph at x+1, y+1)
    if (FAILED(d->CreateTexture(W, H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_font_tex, nullptr))) return;
    D3DLOCKED_RECT lr;
    if (FAILED(g_font_tex->LockRect(0, &lr, nullptr, 0))) { g_font_tex->Release(); g_font_tex = nullptr; return; }
    for (int y = 0; y < H; y++) memset((uint8_t *)lr.pBits + y * lr.Pitch, 0, W * 4);
    const char *chars = "0123456789FPSM.";
    for (int idx = 0; chars[idx]; idx++) {
        const uint8_t *g = glyph_5x7(chars[idx]);
        if (!g) continue;
        int ox = idx * 8 + 1;
        for (int r = 0; r < 7; r++) {
            uint32_t *row = (uint32_t *)((uint8_t *)lr.pBits + (r + 1) * lr.Pitch);
            for (int c = 0; c < 5; c++)
                if (g[r] & (1 << (4 - c))) row[ox + c] = 0xFFFFFFFFu;
        }
    }
    g_font_tex->UnlockRect(0);
}

void update_fps_stats() {
    static uint64_t last_ns = 0;
    static int frames = 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    if (!last_ns) { last_ns = now; return; }
    frames++;
    uint64_t dt = now - last_ns;
    if (dt >= 350000000ull) { // refresh ~3x/sec
        float sec = (float)dt / 1e9f;
        g_fps_val = (float)frames / sec;
        g_ms_val = (sec * 1000.0f) / (float)frames;
        frames = 0;
        last_ns = now;
    }
}

void draw_fps_overlay(IDirect3DDevice9 *d, float w, float h) {
    if (g_fps_mode != 1 && g_fps_mode != 2) return;
    if (!g_font_tex) make_font_texture(d);
    if (!g_font_tex) return;
    char text[32];
    if (g_fps_mode == 1) snprintf(text, sizeof text, "%d FPS", (int)(g_fps_val + 0.5f));
    else snprintf(text, sizeof text, "%d FPS %.1fMS", (int)(g_fps_val + 0.5f), g_ms_val);

    float px = std::max(2.0f, std::floor(h / 240.0f));
    int len = (int)strlen(text);
    float tw = (len * 6 - 1) * px;
    float th = 7 * px;
    float pad_x = 4 * px, pad_y = 2.5f * px, margin = 5 * px;
    float bw = tw + 2 * pad_x, bh = th + 2 * pad_y;
    float bx = (g_fps_corner == 1 || g_fps_corner == 3) ? margin : (w - bw - margin);
    float by = (g_fps_corner == 2 || g_fps_corner == 3) ? (h - bh - margin) : margin;

    // 1. Translucent pill background (2 flat quads)
    Vtx bg[12];
    int bgn = 0;
    rect_px(bg, bgn, 2, bx - 1, by - 1, bx + bw + 1, by + bh + 1, 0x902C313A);
    rect_px(bg, bgn, 2, bx, by, bx + bw, by + bh, 0xC8101318);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2 * bgn, bg, sizeof(Vtx));

    // 2. Crisp point-sampled 1-quad-per-glyph text from 128x16 atlas (max 32 quads)
    Vtx gv[6 * 32];
    int gn = 0;
    uint32_t col = g_fps_val >= 45.0f ? 0xFF8CD98A : g_fps_val >= 25.0f ? 0xFFE5C07B : 0xFFE06C75;
    float cx = bx + pad_x, cy = by + pad_y;
    for (int i = 0; i < len && gn < 32; i++) {
        int idx = glyph_atlas_idx(text[i]);
        if (idx >= 0) {
            float x0 = cx - 0.5f, y0 = cy - 0.5f;
            float x1 = x0 + 5.0f * px, y1 = y0 + 7.0f * px;
            float u0 = (idx * 8 + 1) / 128.0f, u1 = (idx * 8 + 6) / 128.0f;
            float v0 = 1.0f / 16.0f, v1 = 8.0f / 16.0f;
            Vtx *dst = gv + 6 * gn++;
            Vtx q[4] = {{x0, y0, 0, 1, col, u0, v0}, {x1, y0, 0, 1, col, u1, v0},
                        {x0, y1, 0, 1, col, u0, v1}, {x1, y1, 0, 1, col, u1, v1}};
            dst[0] = q[0]; dst[1] = q[1]; dst[2] = q[2];
            dst[3] = q[2]; dst[4] = q[1]; dst[5] = q[3];
        }
        cx += 6 * px;
    }
    if (gn > 0) {
        d->SetTexture(0, g_font_tex);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2 * gn, gv, sizeof(Vtx));
    }
}
static void draw_lockon_reticle(IDirect3DDevice9 *d, float sx, float sy, float w, float h) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    float t = (float)(ts.tv_sec & 1023) + (float)ts.tv_nsec * 1e-9f;
    float pulse = 1.0f + 0.07f * sinf(t * 5.2f);

    // 1. Soft contrast circle + Forged-Gold ring + bright ivory core (using g_tex circle sprite)
    if (g_tex) {
        Vtx cv[6 * 4];
        int cn = 0;
        float r_outer = 0.021f * pulse;
        quad(cv + 6 * cn++, sx, sy, r_outer * 1.18f, w, h, 0x98080B10); // dark halo
        quad(cv + 6 * cn++, sx, sy, r_outer,         w, h, 0xE8D4AF6A); // forged gold ring
        quad(cv + 6 * cn++, sx, sy, r_outer * 0.68f, w, h, 0xA80B0E15); // inner cutout
        quad(cv + 6 * cn++, sx, sy, r_outer * 0.28f, w, h, 0xFFFFF6DC); // center pinpoint
        d->SetTexture(0, g_tex);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2 * cn, cv, sizeof(Vtx));
    }

    // 2. Crisp 4 cardinal Dark Souls ticks (N/S/E/W)
    float cx = sx * w, cy = sy * h;
    float rpx = 0.021f * pulse * h;
    float tk = std::max(2.0f, h * 0.0028f);
    float ln = rpx * 0.58f;
    float gap = rpx * 0.78f;
    Vtx tv[6 * 8];
    int tn = 0;
    uint32_t dark = 0xC0080B10, gold = 0xFFF2D694;
    // Dark outline + Gold ticks (Top, Bottom, Left, Right)
    rect_px(tv, tn, 8, cx - tk - 1, cy - gap - ln - 1, cx + tk + 1, cy - gap + 1, dark);
    rect_px(tv, tn, 8, cx - tk - 1, cy + gap - 1,      cx + tk + 1, cy + gap + ln + 1, dark);
    rect_px(tv, tn, 8, cx - gap - ln - 1, cy - tk - 1, cx - gap + 1, cy + tk + 1, dark);
    rect_px(tv, tn, 8, cx + gap - 1,      cy - tk - 1, cx + gap + ln + 1, cy + tk + 1, dark);
    rect_px(tv, tn, 8, cx - tk, cy - gap - ln, cx + tk, cy - gap, gold);
    rect_px(tv, tn, 8, cx - tk, cy + gap,      cx + tk, cy + gap + ln, gold);
    rect_px(tv, tn, 8, cx - gap - ln, cy - tk, cx - gap, cy + tk, gold);
    rect_px(tv, tn, 8, cx + gap,      cy - tk, cx + gap + ln, cy + tk, gold);
    d->SetTexture(0, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2 * tn, tv, sizeof(Vtx));
}
} // namespace

void touch_draw(IDirect3DDevice9 *d) {
    bool want_fps = (g_fps_mode == 1 || g_fps_mode == 2);
    if (want_fps) update_fps_stats();
    float lock_sx = 0.5f, lock_sy = 0.5f;
    bool want_lock = (lockon_tick(&lock_sx, &lock_sy) != 0);
    bool avail = available();
    bool on = avail && enabled();
    bool want_kbd = avail && (!g_auto_hide_touch || !input_physical_active());
    bool want_cross = avail && hud_screen_crosshair();
    // True early-out: zero D3D9 state churn or render-pass split when nothing is visible.
    if (!on && !want_kbd && !want_cross && !want_fps && !want_lock) return;

    IDirect3DSurface9 *bb = nullptr, *old_rt = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    D3DSURFACE_DESC desc;
    bb->GetDesc(&desc);
    float w = (float)desc.Width, h = (float)desc.Height;
    g_aspect = w / h;
    if ((on || want_kbd || want_cross || want_lock) && !g_tex) make_texture(d);
    if ((on || want_kbd || want_cross) && !g_tex && !want_fps && !want_lock) { bb->Release(); return; }

    // Minimal targeted save/restore instead of D3DSBT_ALL (avoids 1000+ state/matrix/constant copies).
    IDirect3DVertexShader9 *old_vs = nullptr;
    IDirect3DPixelShader9 *old_ps = nullptr;
    IDirect3DVertexDeclaration9 *old_decl = nullptr;
    IDirect3DBaseTexture9 *old_tex0 = nullptr;
    DWORD old_fvf = 0;
    D3DVIEWPORT9 old_vp{};
    static const D3DRENDERSTATETYPE k_rs[] = {
        D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_STENCILENABLE, D3DRS_CULLMODE,
        D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_ALPHATESTENABLE, D3DRS_SCISSORTESTENABLE,
        D3DRS_COLORWRITEENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_ALPHABLENDENABLE,
        D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP
    };
    DWORD old_rs[sizeof(k_rs) / sizeof(k_rs[0])];
    DWORD old_tss0_cop = 0, old_tss0_ca1 = 0, old_tss0_ca2 = 0, old_tss0_aop = 0,
          old_tss0_aa1 = 0, old_tss0_aa2 = 0, old_tss0_tci = 0, old_tss0_ttf = 0,
          old_tss1_cop = 0, old_tss1_aop = 0;
    DWORD old_s0_min = 0, old_s0_mag = 0, old_s0_au = 0, old_s0_av = 0;

    d->GetRenderTarget(0, &old_rt);
    d->GetViewport(&old_vp);
    d->GetVertexShader(&old_vs);
    d->GetPixelShader(&old_ps);
    d->GetVertexDeclaration(&old_decl);
    d->GetFVF(&old_fvf);
    d->GetTexture(0, &old_tex0);
    for (size_t i = 0; i < sizeof(k_rs) / sizeof(k_rs[0]); i++) d->GetRenderState(k_rs[i], &old_rs[i]);
    d->GetTextureStageState(0, D3DTSS_COLOROP, &old_tss0_cop);
    d->GetTextureStageState(0, D3DTSS_COLORARG1, &old_tss0_ca1);
    d->GetTextureStageState(0, D3DTSS_COLORARG2, &old_tss0_ca2);
    d->GetTextureStageState(0, D3DTSS_ALPHAOP, &old_tss0_aop);
    d->GetTextureStageState(0, D3DTSS_ALPHAARG1, &old_tss0_aa1);
    d->GetTextureStageState(0, D3DTSS_ALPHAARG2, &old_tss0_aa2);
    d->GetTextureStageState(0, D3DTSS_TEXCOORDINDEX, &old_tss0_tci);
    d->GetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, &old_tss0_ttf);
    d->GetTextureStageState(1, D3DTSS_COLOROP, &old_tss1_cop);
    d->GetTextureStageState(1, D3DTSS_ALPHAOP, &old_tss1_aop);
    d->GetSamplerState(0, D3DSAMP_MINFILTER, &old_s0_min);
    d->GetSamplerState(0, D3DSAMP_MAGFILTER, &old_s0_mag);
    d->GetSamplerState(0, D3DSAMP_ADDRESSU, &old_s0_au);
    d->GetSamplerState(0, D3DSAMP_ADDRESSV, &old_s0_av);

    bool rt_changed = (old_rt != bb);
    if (rt_changed) d->SetRenderTarget(0, bb);
    D3DVIEWPORT9 vp = {0, 0, desc.Width, desc.Height, 0, 1};
    d->SetViewport(&vp);
    d->BeginScene();
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

    Vtx v[6 * (NB + 2 + 11)];
    int n = 0;
    if (g_tex && (on || want_kbd || want_cross)) {
        d->SetTexture(0, g_tex);
        if (want_kbd) {
            float kx, ky, r = k_kbd.r;
            button_pos(k_kbd, &kx, &ky);
            uint32_t a = platform_text_input(-1) ? 0xF0 : 0x90;
            quad(v + 6 * n++, kx, ky, r, w, h, (k_kbd.color & 0xFFFFFF) | a << 24);
            for (int row = 0; row < 2; row++)
                for (int k = 0; k < 4; k++)
                    quad(v + 6 * n++, kx + (k - 1.5f) * r * 0.36f / g_aspect, ky + (row - 1) * r * 0.34f, r * 0.11f,
                         w, h, 0xFF303030);
            quad(v + 6 * n++, kx, ky + r * 0.4f, r * 0.5f, r * 0.1f, w, h, 0xFF303030);
        }
        if (want_cross) quad(v + 6 * n++, 0.5f, 0.5f, 0.007f, w, h, 0xD0FFFFFF);
        float sx, sy;
        stick_pos(&sx, &sy);
        if (on) {
            quad(v + 6 * n++, sx, sy, STICK_R, w, h, 0x90FFFFFF);
            quad(v + 6 * n++, sx + g_stick_x * STICK_R / g_aspect, sy + g_stick_y * STICK_R, STICK_R * 0.45f, w, h,
                 0xD0FFFFFF);
        }
        for (int i = 0; on && i < NB; i++) {
            float bx, by;
            button_pos(k_buttons[i], &bx, &by);
            uint32_t col = k_buttons[i].color;
            uint32_t a = (g_buttons & k_buttons[i].bit) ? 0xF0 : 0x90;
            quad(v + 6 * n++, bx, by, k_buttons[i].r, w, h, (col & 0xFFFFFF) | a << 24);
        }
        if (n > 0) d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2 * n, v, sizeof(Vtx));
    }
    if (want_lock) draw_lockon_reticle(d, lock_sx, lock_sy, w, h);
    if (want_fps) draw_fps_overlay(d, w, h);
    d->EndScene();

    // Restore minimal saved states
    if (rt_changed) d->SetRenderTarget(0, old_rt);
    d->SetViewport(&old_vp);
    d->SetTexture(0, old_tex0);
    d->SetVertexShader(old_vs);
    d->SetPixelShader(old_ps);
    if (old_decl) d->SetVertexDeclaration(old_decl);
    else d->SetFVF(old_fvf);
    for (size_t i = 0; i < sizeof(k_rs) / sizeof(k_rs[0]); i++) d->SetRenderState(k_rs[i], old_rs[i]);
    d->SetTextureStageState(0, D3DTSS_COLOROP, old_tss0_cop);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, old_tss0_ca1);
    d->SetTextureStageState(0, D3DTSS_COLORARG2, old_tss0_ca2);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, old_tss0_aop);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, old_tss0_aa1);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG2, old_tss0_aa2);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, old_tss0_tci);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, old_tss0_ttf);
    d->SetTextureStageState(1, D3DTSS_COLOROP, old_tss1_cop);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, old_tss1_aop);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, old_s0_min);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, old_s0_mag);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, old_s0_au);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, old_s0_av);
    if (old_vs) old_vs->Release();
    if (old_ps) old_ps->Release();
    if (old_decl) old_decl->Release();
    if (old_tex0) old_tex0->Release();
    if (old_rt) old_rt->Release();
    bb->Release();
}

extern "C" int touch_available(void) { return available(); }

static std::string cfg_path() { return std::string(g_save_dir) + "/touch.cfg"; }

// Port settings kept beside the saves: "<touch controls> <nintendo layout> <skip cutscenes>".
static bool g_nintendo, g_skip_cutscenes;
extern "C" void input_set_nintendo(int on);
extern "C" void input_set_skip_cutscenes(int on);
static void save_cfg() {
    if (FILE *f = fopen(cfg_path().c_str(), "w")) {
        fprintf(f, "%d %d %d\n", g_touch_on, g_nintendo, g_skip_cutscenes);
        fclose(f);
    }
}
static uint32_t guest_str(const char *s) {
    uint32_t g = gmalloc((uint32_t)strlen(s) + 1);
    memcpy(MEM + g, s, strlen(s) + 1);
    return g;
}

#ifdef GAME_MARVEL
// Video Settings in LEGO Marvel (widget menu at 0x8E9F60 / input 0x8E31B0).
// The display mode object at 0x1952470 holds the mode list (+0x1B8, 16-byte
// {w, h, refresh, ?} entries), its count (+0x1B4), the current mode (+0x1D4)
// and VSync (+0x1D8: 0 off, 1 on, 2 adaptive). Rows: 0 Screen Resolution
// (shown as Resolution Scale), 1 Refresh Rate (now Nintendo Button Layout),
// 2 VSync (now Touch Controls), 3 Aspect Ratio (held at From Screen-Res).
// Labels come from the text lookup 0x584500 by key; ours replace four keys.
const uint32_t M_MODES = 0x1952628, M_MODE = 0x1952644, M_VSYNC = 0x1952648;
const uint32_t M_ASPECT_MENU = 0x196C97C, M_TEXT_ON = 0x19937E8, M_TEXT_OFF = 0x19937EC;
const uint32_t M_SET_TEXT = 0x90D230;  // thiscall widget_text::set(const char *)
static uint32_t g_scale_text[11];      // "0.0" .. "1.0"
static int g_in_refresh_step;          // refresh prev/next pressed on the Nintendo row

static uint32_t guest_text(const char *s);
static void set_widget_text(CPU *c, uint32_t widget, uint32_t text) {
    if (!widget || !text) return;
    uint32_t eax = c->r[0], ecx = c->r[1], edx = c->r[2];
    c->r[1] = widget + 0x16C;
    rt_invoke(c, M_SET_TEXT, 1, &text);
    c->r[0] = eax; c->r[1] = ecx; c->r[2] = edx;
}

// Text lookup by key (cdecl key, flag -> char *).
extern "C" void f_584500_guest(CPU *c);
extern "C" void f_584500(CPU *c) {
    static const struct { const char *key, *text; } k_relabel[] = {
        {"PCSTRING_VIDEOSETTINGS", "Video and Port Settings"},
        {"PC_SETTINGS_VIDEO", "Video and Port Settings"},
        {"PCSTRING_SCREEN_RES", "Resolution Scale"},
        {"PCSTRING_REFRESHRATE", "Nintendo Button Layout"},
        {"PCSTRING_VERTICALSYNC", "Touch Controls"},
    };
    static uint32_t s_text[5];
    uint32_t key = ARG(0);
    f_584500_guest(c);
    if (!key || !available()) return;
    const char *k = (const char *)MEM + key;
    for (int i = 0; i < 5; i++)
        if (!strcmp(k, k_relabel[i].key)) {
            if (!s_text[i]) s_text[i] = guest_text(k_relabel[i].text);
            c->r[0] = s_text[i];
        }
}

// Values: the game writes each row's text, then ours overwrite rows 0-2.
extern "C" void f_8E9F60_guest(CPU *c);
extern "C" void f_8E9F60(CPU *c) {
    uint32_t self = c->r[1];
    if (available()) M32(M_ASPECT_MENU) = 3;
    f_8E9F60_guest(c);
    if (!available() || !self || !M32(M_MODES)) return;
    uint32_t rows = M32(self + 0x40);
    if (!rows) return;
    uint32_t w = M32(M32(M_MODES) + M32(M_MODE) * 16);
    int ww = 1280, wh = 720;
    SDL_GetWindowSize((SDL_Window *)platform_window(), &ww, &wh);
    int tenths = ww > 0 ? (int)((w * 10 + ww / 2) / ww) : 10;
    if (tenths < 0) tenths = 0;
    if (tenths > 10) tenths = 10;
    if (!g_scale_text[tenths]) {
        char b[8];
        snprintf(b, sizeof b, "%d.%d", tenths / 10, tenths % 10);
        g_scale_text[tenths] = guest_text(b);
    }
    uint32_t on = M32(M_TEXT_ON), off = M32(M_TEXT_OFF);
    set_widget_text(c, M32(rows + 0), g_scale_text[tenths]);
    set_widget_text(c, M32(rows + 4), g_nintendo ? on : off);
    set_widget_text(c, M32(rows + 8), g_touch_on ? on : off);
}

// Input: left/right/select on the Refresh row step the refresh rate
// (0x6D3600 / 0x6D3670, thiscall on the mode object); on the VSync row they
// cycle the VSync value. Both become toggles of our settings instead.
extern "C" void f_6D3600_guest(CPU *c);
// a swallowed call still pops its return address, as the guest's ret would
extern "C" void f_6D3600(CPU *c) { if (!g_in_refresh_step) { f_6D3600_guest(c); return; } g_in_refresh_step = 2; c->r[4] += 4; }
extern "C" void f_6D3670_guest(CPU *c);
extern "C" void f_6D3670(CPU *c) { if (!g_in_refresh_step) { f_6D3670_guest(c); return; } g_in_refresh_step = 2; c->r[4] += 4; }
extern "C" void f_8E31B0_guest(CPU *c);
extern "C" void f_8E31B0(CPU *c) {
    if (!available()) { f_8E31B0_guest(c); return; }
    uint32_t vsync = M32(M_VSYNC);
    g_in_refresh_step = 1;
    f_8E31B0_guest(c);
    bool changed = false;
    if (g_in_refresh_step == 2) {
        g_nintendo = !g_nintendo;
        input_set_nintendo(g_nintendo);
        changed = true;
    }
    g_in_refresh_step = 0;
    if (M32(M_VSYNC) != vsync) {
        M32(M_VSYNC) = vsync;
        g_touch_on = !g_touch_on;
        changed = true;
    }
    M32(M_ASPECT_MENU) = 3;
    if (changed) save_cfg();
}

// pcconfig "Widescreen"/"AspectRatio" setter (cdecl, pointer to the config
// value): the aspect lands in 0x1470FCC; 3 (From Screen-Res) applies the
// screen's aspect 0x1952638 through thiscall 0x5A8320 on 0x183C850.
const uint32_t M_ASPECT = 0x1470FCC, M_SCREEN_ASPECT = 0x1952638;
const uint32_t M_APPLY_ASPECT = 0x5A8320, M_ASPECT_OBJ = 0x183C850;
extern "C" void f_6D8F00_guest(CPU *c);
extern "C" void f_6D8F00(CPU *c) {
    f_6D8F00_guest(c);
    if (!available() || M32(M_ASPECT) == 3) return;
    uint32_t eax = c->r[0], ecx = c->r[1], a = M32(M_SCREEN_ASPECT);
    M32(M_ASPECT) = 3;
    c->r[1] = M_ASPECT_OBJ;
    rt_invoke(c, M_APPLY_ASPECT, 1, &a);
    c->r[0] = eax; c->r[1] = ecx;
}

// Graphics quality starts at its lowest on every launch (the phone can't load
// the high-quality shader set in reasonable time). pcconfig setters and the
// vendor-based defaults picker (0x6DAF30) run as usual, then these win.
// Shader 0x1470FD0/0x1470FD8 (+0x138C4E6, 0x183D6E0 bit 0x4000000),
// shadow 0x1470FD4 (setter clamps to 1..3), texture 0x1470FDC, and in
// 0x183D6E4: FSAA/EdgeAA 0x200000, soft particles 0x80000 and the effects
// (bloom 0x2, process colour 0x4, DoF 0x8, exposure 0x10, soft shadows 0x100,
// SSR 0x200, SSAO 0x400, speed blur 0x1000, motion blur 0x2000, ring 0x4000,
// lens filter 0x8000, water distortion 0x10000, edge highlight 0x20000000).
// AllowVendorExtensions (0x1471010) is off too.
// Low is the default: on the first launch (no save/low_defaults_v3_done) every
// setting is forced low as pcconfig.txt loads, and pcconfig.txt itself is
// rewritten to low, so later launches start low and keep menu changes. The
// vendor presets picker (0x6DAF30, the game's own "defaults") is always low.
static const struct { const char *key; int value; } k_low_cfg[] = {
    {"ShaderQuality", 0}, {"ShadowQuality", 1}, {"TextureQuality", 0}, {"FSAA", 0}, {"EdgeAA", 0},
    {"EdgeAAEnabled", 0}, {"SoftParticles", 0}, {"BloomEnabled", 0}, {"ExposureControlEnabled", 0},
    {"DoFEnabled", 0}, {"SoftShadowsEnabled", 0}, {"SpeedBlurEnabled", 0}, {"MotionBlurEnabled", 0},
    {"ProcessColourEnabled", 0}, {"WaterDistortionEnabled", 0}, {"SSAOEnabled", 0},
    {"LensFilterEnabled", 0}, {"RingEffectEnabled", 0}, {"ScreenSpaceReflectionsEnabled", 0},
    {"EdgeHightlightEnabled", 0}, {"AllowVendorExtensions", 0}, {"IgnoreVendorPresets", 1},
};

static bool find_ci(const std::string &dir, const char *name, std::string &out, int depth) {
    DIR *d = opendir(dir.c_str());
    if (!d) return false;
    bool hit = false;
    while (struct dirent *de = readdir(d)) {
        if (de->d_name[0] == '.') continue;
        std::string p = dir + "/" + de->d_name;
        if (!strcasecmp(de->d_name, name)) { out = p; hit = true; break; }
        struct stat st;
        if (depth > 0 && stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode) &&
            strcasecmp(de->d_name, "CachedShaders") && find_ci(p, name, out, depth - 1)) { hit = true; break; }
    }
    closedir(d);
    return hit;
}

static void rewrite_pcconfig_low() {
    std::string path;
    if (!find_ci(g_save_dir, "pcconfig.txt", path, 6)) { LOG("low defaults: no pcconfig.txt yet"); return; }
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return;
    std::string text, line, out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    fclose(f);
    bool seen[sizeof k_low_cfg / sizeof k_low_cfg[0]] = {};
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? text.size() : e + 1;
        size_t k0 = line.find_first_not_of(" \t"), k1 = line.find_first_of(" \t=", k0);
        if (k0 != std::string::npos && k1 != std::string::npos) {
            std::string key = line.substr(k0, k1 - k0);
            for (size_t i = 0; i < sizeof k_low_cfg / sizeof k_low_cfg[0]; i++)
                if (!strcasecmp(key.c_str(), k_low_cfg[i].key)) {
                    size_t v0 = line.find_first_not_of(" \t=", k1);
                    size_t v1 = v0 == std::string::npos ? std::string::npos : line.find_first_of(" \t\r", v0);
                    std::string tail = v1 == std::string::npos ? (line.size() && line.back() == '\r' ? "\r" : "") : line.substr(v1);
                    line = line.substr(0, v0 == std::string::npos ? line.size() : v0) + std::to_string(k_low_cfg[i].value) + tail;
                    seen[i] = true;
                }
        }
        out += line;
        if (e != std::string::npos) out += '\n';
    }
    if ((f = fopen(path.c_str(), "wb"))) {
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
    }
    int missing = 0;
    for (bool s : seen) missing += !s;
    LOG("low defaults: rewrote %s (%d keys not present)", path.c_str(), missing);
}

static void restore_pcconfig_defaults() {
    std::string path;
    if (!find_ci(g_save_dir, "pcconfig.txt", path, 6)) { LOG("defaults: no pcconfig.txt yet"); return; }
    std::string bak = path.substr(0, path.size() - 12) + "pcconfig_low.bak";
    LOG("defaults: moved %s aside (%s) so the game uses its own defaults",
        path.c_str(), rename(path.c_str(), bak.c_str()) == 0 ? "ok" : strerror(errno));
}

static bool first_launch_low() {
    static int v = -1;
    if (v < 0) {
        std::string marker = std::string(g_save_dir) + "/v015_defaults_done";
        struct stat st;
        v = stat(marker.c_str(), &st) != 0;
        if (v) {
            restore_pcconfig_defaults();
            if (FILE *f = fopen(marker.c_str(), "w")) fclose(f);
        }
    }
    return v;
}
static void force_low_quality_now() {
    M32(0x1470FD0) = 0; M32(0x1470FD8) = 0; M8(0x138C4E6) = 0;
    M32(0x183D6E0) &= ~0x4000000u;
    M32(0x1470FD4) = 1; M32(0x183D6E4) |= 0x80u;
    M32(0x1470FDC) = 0;
    M32(0x183D6E4) &= ~(0x200000u | 0x80000u | 0x2u | 0x4u | 0x8u | 0x10u | 0x100u | 0x200u |
                        0x400u | 0x1000u | 0x2000u | 0x4000u | 0x8000u | 0x10000u | 0x20000000u);
    M8(0x1471010) = 0;
}
// 0.2.6 (TJ: back to 0.1.5): nothing is forced; the game's own defaults apply.
// The first launch of this version moves the low pcconfig.txt aside once
// (pcconfig_low.bak) so the game recreates it with its defaults.
static void force_low_quality() {}
extern "C" void port_restore_defaults(void) { (void)first_launch_low(); }
#define LOW_QUALITY_HOOK(addr) \
    extern "C" void f_##addr##_guest(CPU *c); \
    extern "C" void f_##addr(CPU *c) { f_##addr##_guest(c); force_low_quality(); }
LOW_QUALITY_HOOK(6D8ED0)  // FSAA / EdgeAA
LOW_QUALITY_HOOK(6D8F70)  // ShaderQuality
LOW_QUALITY_HOOK(6D8FB0)  // ShadowQuality
LOW_QUALITY_HOOK(6D3BD0)  // TextureQuality
LOW_QUALITY_HOOK(6D9000)  // SoftParticles
extern "C" void f_6DAF30_guest(CPU *c);   // defaults by GPU vendor/device: always low
extern "C" void f_6DAF30(CPU *c) { f_6DAF30_guest(c); }
LOW_QUALITY_HOOK(6D9040)  // BloomEnabled
LOW_QUALITY_HOOK(6D9070)  // ExposureControlEnabled
LOW_QUALITY_HOOK(6D90A0)  // DoFEnabled
LOW_QUALITY_HOOK(6D90D0)  // SoftShadowsEnabled
LOW_QUALITY_HOOK(6D9100)  // SpeedBlurEnabled
LOW_QUALITY_HOOK(6D9130)  // MotionBlurEnabled
LOW_QUALITY_HOOK(6D9160)  // ProcessColourEnabled
LOW_QUALITY_HOOK(6D9190)  // WaterDistortionEnabled
LOW_QUALITY_HOOK(6D91C0)  // SSAOEnabled
LOW_QUALITY_HOOK(6D9280)  // LensFilterEnabled
LOW_QUALITY_HOOK(6D91F0)  // RingEffectEnabled
LOW_QUALITY_HOOK(6D9220)  // ScreenSpaceReflectionsEnabled
LOW_QUALITY_HOOK(6D9250)  // EdgeHightlightEnabled
LOW_QUALITY_HOOK(6D3DC0)  // AllowVendorExtensions

static uint32_t guest_text(const char *s) {
    uint32_t g = gmalloc((uint32_t)strlen(s) + 1);
    memcpy(MEM + g, s, strlen(s) + 1);
    return g;
}

// Port settings come from save/touch.cfg ("<touch controls> <nintendo layout>"),
// touch on by default.
static void load_cfg_marvel() {
    if (FILE *f = fopen(cfg_path().c_str(), "r")) {
        int t = 1, n = 0;
        if (fscanf(f, "%d %d", &t, &n) >= 1) { g_touch_on = t != 0; g_nintendo = n != 0; }
        fclose(f);
    }
    input_set_nintendo(g_nintendo);
}
#endif
#ifdef GAME_BATMAN
// Video (and Port) Settings item input handler. Items: 0 Screen Resolution
// (shown as Resolution Scale, see d3d9_bridge.cpp), 1 Refresh Rate (now
// Nintendo Button Layout), 2 VSync (now Touch Controls), 3 Aspect Ratio (now
// Skip Cutscenes). Runs the game's code for the others, then keeps any change
// it made to the VSync byte as the touch-controls choice.
extern "C" void f_6C42C0_guest(CPU *c);
extern "C" void f_6C42C0(CPU *c) {
    // arg: menu input state; +0x0A item index, +0x5C/+0x60 left/right,
    // +0x68 Back pressed, which reverts the menu's values (ours is restored
    // by enabled()).
    uint32_t in = ARG(0);
    int item = (int16_t)M16(in + 0xA);
    bool back = M32(in + 0x68) != 0;
    if (available() && !back && (item == 1 || item == 3)) {
        if (M32(in + 0x5C) || M32(in + 0x60)) {
            if (item == 1) {
                g_nintendo = !g_nintendo;
                input_set_nintendo(g_nintendo);
                LOG("touch: nintendo layout %s", g_nintendo ? "on" : "off");
            } else {
                g_skip_cutscenes = !g_skip_cutscenes;
                input_set_skip_cutscenes(g_skip_cutscenes);
                LOG("touch: skip cutscenes %s", g_skip_cutscenes ? "on" : "off");
            }
            save_cfg();
            M32(0x99E380) = M32(0x99E390);  // as the game does on a change (menu sound)
        }
        RETC(0);
    }
    uint8_t before = M8(G_VSYNC_OPTION);
    f_6C42C0_guest(c);
    uint8_t after = M8(G_VSYNC_OPTION);
    if (!available() || back || item != 2 || after == before) return;
    g_touch_on = after != 0;
    save_cfg();
    LOG("touch: controls %s", g_touch_on ? "on" : "off");
}

// Video Settings draw: values for the repurposed items. The value formats are
// patched in touch_setup_guest ("%s: %d.%d" and "%s: %s"); the current mode
// entry is swapped for the scale digits and On/Off text just while it draws.
extern "C" void f_6C80D0_guest(CPU *c);
extern "C" void f_6C80D0(CPU *c) {
    if (!available() || !M32(0x9D0EEC)) { f_6C80D0_guest(c); return; }  // no mode list yet
    uint32_t mode = M32(0x9D0EEC) + M32(0x9D0F38) * 16;
    uint32_t w = M32(mode), h = M32(mode + 4), hz = M32(mode + 8);
    int ww = 1280, wh = 720;
    SDL_GetWindowSize((SDL_Window *)platform_window(), &ww, &wh);
    int tenths = ww > 0 ? (int)((w * 10 + ww / 2) / ww) : 10;
    if (tenths < 2) tenths = 2;
    if (tenths > 10) tenths = 10;
    M32(mode) = tenths / 10;
    M32(mode + 4) = tenths % 10;
    M32(mode + 8) = M32(g_nintendo ? 0x9D588C : 0x9D5890);  // the game's "On"/"Off"
    // Aspect Ratio value: its case 3 prints "%s: %s" with the string at 0x9D58B0.
    uint32_t aspect = M32(0xAD7294), aspect_text = M32(0x9D58B0);
    M32(0xAD7294) = 3;
    M32(0x9D58B0) = M32(g_skip_cutscenes ? 0x9D588C : 0x9D5890);
    f_6C80D0_guest(c);
    M32(mode) = w;
    M32(mode + 4) = h;
    M32(mode + 8) = hz;
    M32(0xAD7294) = aspect;
    M32(0x9D58B0) = aspect_text;
}

// The display mode list builder (0x52E2D0) drops modes under 640x480, which
// hides the low resolution scales. It sorts the surviving modes with qsort
// right after filtering (return address 0x52E3BD); refill the array with every
// scaled mode there, so the rest of the builder sees them all.
extern "C" void f_7401A0_guest(CPU *c);
extern "C" void bridge_scaled_mode(uint32_t i, uint32_t *w, uint32_t *h);
extern "C" void f_7401A0(CPU *c) {
    if (available() && M32(c->r[4]) == 0x52E3BD && ARG(2) == 16) {
        uint32_t base = ARG(0), n = ARG(1), obj = c->r[7];  // edi = display object
        for (uint32_t i = 0; i < n; i++) {
            uint32_t w, h;
            bridge_scaled_mode(i, &w, &h);
            M32(base + i * 16) = w;
            M32(base + i * 16 + 4) = h;
            M32(base + i * 16 + 8) = 60;
            M32(base + i * 16 + 12) = 0x16;  // D3DFMT_X8R8G8B8, as enumerated
        }
        M32(obj + 0x618) = n;
    }
    f_7401A0_guest(c);
}

// pcconfig "Widescreen" setter, used at load and by the menu's Accept.
extern "C" void f_524860_guest(CPU *c);
extern "C" void f_524860(CPU *c) {
    f_524860_guest(c);
    if (available()) M32(G_ASPECT) = ASPECT_FROM_RES;
}

#endif
extern "C" void touch_setup_guest(void) {
#ifdef GAME_MARVEL
    load_cfg_marvel();
    return;
#endif
#ifdef GAME_SKYRIM
    /* Android launcher writes touch.cfg, controller.cfg, and hud.cfg. */
    if (FILE *f = fopen(cfg_path().c_str(), "r")) {
        int t = 1, n = 0;
        if (fscanf(f, "%d %d", &t, &n) >= 1) { g_touch_on = t != 0; g_nintendo = n != 0; }
        fclose(f);
    }
    input_set_nintendo(g_nintendo);
    {
        std::string cp = std::string(g_save_dir) + "/controller.cfg";
        if (FILE *f = fopen(cp.c_str(), "r")) {
            int dz = 10, inv = 0, rumb = 1, ah = 1, combos = 1, lockon = 1;
            int got = fscanf(f, "%d %d %d %d %d %d", &dz, &inv, &rumb, &ah, &combos, &lockon);
            if (got >= 1) {
                input_set_controller_opts(dz, inv, rumb);
                g_auto_hide_touch = ah != 0;
                input_set_combos(got >= 5 ? (combos != 0) : 1);
                lockon_set_enabled(got >= 6 ? (lockon != 0) : 1);
            }
            fclose(f);
        }
        std::string hp = std::string(g_save_dir) + "/hud.cfg";
        if (FILE *f = fopen(hp.c_str(), "r")) {
            int m = 0, c = 0;
            if (fscanf(f, "%d %d", &m, &c) >= 1) { g_fps_mode = m; g_fps_corner = c; }
            fclose(f);
        }
    }
    return;
#endif
    if (!available()) return;
    if (FILE *f = fopen(cfg_path().c_str(), "r")) {
        int t = 1, n = 0, k = 0;
        if (fscanf(f, "%d %d %d", &t, &n, &k) >= 1) { g_touch_on = t != 0; g_nintendo = n != 0; g_skip_cutscenes = k != 0; }
        fclose(f);
    }
    input_set_nintendo(g_nintendo);
    input_set_skip_cutscenes(g_skip_cutscenes);
    M8(G_VSYNC_OPTION) = g_touch_on;
    M32(G_ASPECT) = M32(G_ASPECT_MENU) = ASPECT_FROM_RES;
    uint32_t touch = guest_str("Touch Controls"), quit = guest_str("Quit Game"),
             scale = guest_str("Resolution Scale"), layout = guest_str("Nintendo Button Layout"),
             skip = guest_str("Skip Cutscenes"), title = guest_str("Video and Port Settings");
    strcpy((char *)MEM + 0x872A10, "%s: %d.%d");  // was "%s: %d x %d"
    strcpy((char *)MEM + 0x872A04, "%s: %s");     // was "%s: %dHz"
    // PC menu text tables (one per language): { id, char *text } pairs in .data.
    // Ids: 1 Quit to Windows, 0x12 Video Settings, 0x13 Screen Resolution,
    // 0x14 Refresh Rate, 0x15 Vertical Sync, 0x16 Aspect Ratio.
    int n = 0;
    for (uint32_t a = 0x934008; a < 0x934000 + 0x8A000 - 12; a += 4) {
        if (M32(a) != 0x15 || M32(a - 8) != 0x14 || M32(a + 8) != 0x16) continue;
        M32(a + 4) = touch;
        M32(a - 4) = layout;
        M32(a + 12) = skip;
        if (M32(a - 16) == 0x13) M32(a - 12) = scale;
        if (M32(a - 24) == 0x12) M32(a - 20) = title;
        n++;
        // "Quit to Windows" (id 1) sits 0x14 entries earlier in the same table.
        uint32_t q = a - 0x14 * 8;
        if (M32(q) == 1 && !strcmp((const char *)MEM + M32(q + 4), "Quit to Windows")) M32(q + 4) = quit;
    }
    LOG("touch: relabelled %d menu tables", n);
}
