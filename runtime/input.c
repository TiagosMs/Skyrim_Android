/* Input: XInput 1.3 shims backed by SDL game controllers (with raw SDL_Joystick
 * fallback for unmapped Android Bluetooth/USB pads), plus a virtual pad fed by
 * the keyboard (desktop) and the touch overlay (Android). */
#include "rt.h"
#include <SDL2/SDL.h>
#include <math.h>
#include <string.h>

typedef struct {
    SDL_GameController *gc;
    SDL_Joystick *joy;
    SDL_JoystickID id;
} PadSlot;

static PadSlot g_pads[4];
static struct {
    uint16_t buttons;
    uint8_t lt, rt;
    int16_t lx, ly, rx, ry;
} g_virt;
static uint32_t g_packet;
static int g_nintendo;        /* swap A/B and X/Y on physical controllers */
static int g_deadzone_pct = 10;
static int g_invert_y = 0;
static int g_rumble_on = 1;
static int g_combos_on = 1;
static int g_phys_active = 0; /* set on physical pad input, cleared by touch screen tap */
static volatile int g_menu_open = 0;

void input_set_menu_open(int open) {
    __atomic_store_n(&g_menu_open, open ? 1 : 0, __ATOMIC_RELEASE);
    g_packet++;
}
void input_set_nintendo(int on) { g_nintendo = on; g_packet++; }
void input_set_combos(int on) { g_combos_on = on != 0; }
void input_set_controller_opts(int deadzone_pct, int invert_y, int rumble_on) {
    if (deadzone_pct < 0) deadzone_pct = 0;
    if (deadzone_pct > 40) deadzone_pct = 40;
    g_deadzone_pct = deadzone_pct;
    g_invert_y = invert_y != 0;
    g_rumble_on = rumble_on != 0;
    g_packet++;
}
int input_physical_active(void) { return g_phys_active; }
void input_notify_touch(void) { g_phys_active = 0; }
int input_has_physical_pad(void) {
    for (int i = 0; i < 4; i++) if (g_pads[i].gc || g_pads[i].joy) return 1;
    return 0;
}

static void open_pad_index(int device_index) {
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device_index);
    for (int i = 0; i < 4; i++)
        if ((g_pads[i].gc || g_pads[i].joy) && g_pads[i].id == id) return;
    int slot = -1;
    for (int i = 0; i < 4; i++)
        if (!g_pads[i].gc && !g_pads[i].joy) { slot = i; break; }
    if (slot < 0) return;

    if (SDL_IsGameController(device_index)) {
        SDL_GameController *gc = SDL_GameControllerOpen(device_index);
        if (gc) {
            g_pads[slot].gc = gc;
            g_pads[slot].joy = NULL;
            g_pads[slot].id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc));
            g_phys_active = 1;
            LOG("input: opened controller slot %d: %s", slot, SDL_GameControllerName(gc));
            return;
        }
    }
    /* Fallback for generic Android USB/BT pads missing from SDL's mapping DB */
    SDL_Joystick *joy = SDL_JoystickOpen(device_index);
    if (joy) {
        const char *name = SDL_JoystickName(joy);
        /* Ignore non-gamepad sensors if any slipped through */
        if (SDL_JoystickNumButtons(joy) < 4 && SDL_JoystickNumAxes(joy) < 2) {
            SDL_JoystickClose(joy);
            return;
        }
        g_pads[slot].gc = NULL;
        g_pads[slot].joy = joy;
        g_pads[slot].id = SDL_JoystickInstanceID(joy);
        g_phys_active = 1;
        LOG("input: opened fallback joystick slot %d: %s (%d axes, %d btns, %d hats)",
            slot, name ? name : "?", SDL_JoystickNumAxes(joy),
            SDL_JoystickNumButtons(joy), SDL_JoystickNumHats(joy));
    }
}

static void close_pad_id(SDL_JoystickID id) {
    for (int i = 0; i < 4; i++) {
        if ((g_pads[i].gc || g_pads[i].joy) && g_pads[i].id == id) {
            if (g_pads[i].gc) SDL_GameControllerClose(g_pads[i].gc);
            else if (g_pads[i].joy) SDL_JoystickClose(g_pads[i].joy);
            g_pads[i].gc = NULL;
            g_pads[i].joy = NULL;
            g_pads[i].id = -1;
            LOG("input: closed controller slot %d", i);
        }
    }
    if (!input_has_physical_pad()) g_phys_active = 0;
}

void input_init_devices(void) {
    int n = SDL_NumJoysticks();
    for (int i = 0; i < n; i++) open_pad_index(i);
}

/* Skip Cutscenes (LEGO Batman only) */
static int g_skip_cutscenes;
void input_set_skip_cutscenes(int on) { g_skip_cutscenes = on; }
static int in_cutscene_level(void) {
#ifndef GAME_BATMAN
    return 0;
#endif
    uint32_t w = M32(0x960894), lv = w >= 0x10000 ? M32(w + 0x12C) : 0;
    if (lv < 0x10000) lv = M32(0xACA89C);
    return lv >= 0x10000 && (M8(lv + 0x64) & 0xE0);
}
static uint16_t skip_tap(void) {
    if (!g_skip_cutscenes || !in_cutscene_level()) return 0;
    uint32_t t = SDL_GetTicks() % 300;
    return t < 60 ? 0x10 : (t >= 150 && t < 210) ? 0x1000 : 0;
}

static const struct { SDL_Keycode key; uint16_t bit; } k_keymap[] = {
    {SDLK_UP, 0x1}, {SDLK_DOWN, 0x2}, {SDLK_LEFT, 0x4}, {SDLK_RIGHT, 0x8},
    {SDLK_RETURN, 0x10}, {SDLK_ESCAPE, 0x20}, {SDLK_SPACE, 0x1000}, {SDLK_LCTRL, 0x2000},
    {SDLK_LSHIFT, 0x4000}, {SDLK_TAB, 0x8000}, {SDLK_q, 0x100}, {SDLK_e, 0x200},
};

void input_set_virtual(uint16_t buttons, int16_t lx, int16_t ly, int16_t rx, int16_t ry, uint8_t lt, uint8_t rt) {
    g_virt.buttons = buttons;
    g_virt.lx = lx; g_virt.ly = ly; g_virt.rx = rx; g_virt.ry = ry;
    g_virt.lt = lt; g_virt.rt = rt;
    g_packet++;
}

void input_handle_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_CONTROLLERDEVICEADDED:
        open_pad_index(e->cdevice.which);
        break;
    case SDL_JOYDEVICEADDED:
        open_pad_index(e->jdevice.which);
        break;
    case SDL_CONTROLLERDEVICEREMOVED:
        close_pad_id(e->cdevice.which);
        break;
    case SDL_JOYDEVICEREMOVED:
        close_pad_id(e->jdevice.which);
        break;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_JOYBUTTONDOWN:
        g_phys_active = 1;
        g_packet++;
        break;
    case SDL_CONTROLLERAXISMOTION:
    case SDL_JOYAXISMOTION:
        if (e->caxis.value > 8000 || e->caxis.value < -8000) g_phys_active = 1;
        break;
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        for (unsigned i = 0; i < sizeof k_keymap / sizeof k_keymap[0]; i++)
            if (k_keymap[i].key == e->key.keysym.sym) {
                if (e->type == SDL_KEYDOWN) g_virt.buttons |= k_keymap[i].bit;
                else g_virt.buttons &= (uint16_t)~k_keymap[i].bit;
                g_packet++;
            }
        {
            static int held[4];
            static const SDL_Keycode wasd[4] = {SDLK_w, SDLK_a, SDLK_s, SDLK_d};
            for (int i = 0; i < 4; i++)
                if (e->key.keysym.sym == wasd[i]) held[i] = e->type == SDL_KEYDOWN;
            g_virt.lx = (int16_t)((held[3] ? 32767 : 0) - (held[1] ? 32767 : 0));
            g_virt.ly = (int16_t)((held[0] ? 32767 : 0) - (held[2] ? 32767 : 0));
            g_packet++;
        }
        break;
    }
}

static void apply_deadzone(int16_t *x, int16_t *y) {
    if (g_deadzone_pct <= 0 || (*x == 0 && *y == 0)) return;
    float fx = *x * (1.0f / 32767.0f), fy = *y * (1.0f / 32767.0f);
    float mag = sqrtf(fx * fx + fy * fy);
    float dz = g_deadzone_pct / 100.0f;
    if (mag <= dz) { *x = 0; *y = 0; return; }
    float scale = (mag - dz) / (1.0f - dz);
    if (scale > 1.0f) scale = 1.0f;
    float nx = (fx / mag) * scale, ny = (fy / mag) * scale;
    if (nx > 1.0f) nx = 1.0f; else if (nx < -1.0f) nx = -1.0f;
    if (ny > 1.0f) ny = 1.0f; else if (ny < -1.0f) ny = -1.0f;
    *x = (int16_t)(nx * 32767.0f);
    *y = (int16_t)(ny * 32767.0f);
}

static uint16_t maybe_swap_nintendo(uint16_t b) {
    if (!g_nintendo) return b;
    return (uint16_t)((b & 0x0FFF) | ((b & 0x1000) << 1) | ((b & 0x2000) >> 1) |
                      ((b & 0x4000) << 1) | ((b & 0x8000) >> 1));
}

static void read_fallback_joy(SDL_Joystick *j, uint16_t *out_b, uint8_t *out_lt, uint8_t *out_rt,
                              int16_t *out_lx, int16_t *out_ly, int16_t *out_rx, int16_t *out_ry) {
    uint16_t b = 0;
    int nb = SDL_JoystickNumButtons(j);
    int na = SDL_JoystickNumAxes(j);
    /* Standard Android Gamepad button layout (SDL Android joystick driver) */
    static const struct { int idx; uint16_t bit; } jmap[] = {
        {0, 0x1000}, /* A */ {1, 0x2000}, /* B */ {2, 0x4000}, /* X */ {3, 0x8000}, /* Y */
        {4, 0x0020}, /* Back */ {6, 0x0010}, /* Start */
        {7, 0x0040}, /* L3 */ {8, 0x0080}, /* R3 */
        {9, 0x0100}, /* LB */ {10, 0x0200}, /* RB */
        {11, 0x0001}, /* D-Up */ {12, 0x0002}, /* D-Down */
        {13, 0x0004}, /* D-Left */ {14, 0x0008}, /* D-Right */
    };
    for (unsigned i = 0; i < sizeof jmap / sizeof jmap[0]; i++)
        if (jmap[i].idx < nb && SDL_JoystickGetButton(j, jmap[i].idx)) b |= jmap[i].bit;
    if (SDL_JoystickNumHats(j) > 0) {
        Uint8 h = SDL_JoystickGetHat(j, 0);
        if (h & SDL_HAT_UP) b |= 0x0001;
        if (h & SDL_HAT_DOWN) b |= 0x0002;
        if (h & SDL_HAT_LEFT) b |= 0x0004;
        if (h & SDL_HAT_RIGHT) b |= 0x0008;
    }
    *out_b = maybe_swap_nintendo(b);
    *out_lx = na > 0 ? SDL_JoystickGetAxis(j, 0) : 0;
    *out_ly = na > 1 ? (int16_t)~SDL_JoystickGetAxis(j, 1) : 0;
    *out_rx = na > 2 ? SDL_JoystickGetAxis(j, 2) : 0;
    *out_ry = na > 3 ? (int16_t)~SDL_JoystickGetAxis(j, 3) : 0;
    int lt_raw = na > 4 ? SDL_JoystickGetAxis(j, 4) : -32768;
    int rt_raw = na > 5 ? SDL_JoystickGetAxis(j, 5) : -32768;
    *out_lt = (uint8_t)((lt_raw + 32768) >> 8);
    *out_rt = (uint8_t)((rt_raw + 32768) >> 8);
}

static void fill_state(int idx, uint32_t g) {
    uint16_t b = 0;
    uint8_t lt = 0, rt = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    if (idx >= 0 && idx < 4) {
        if (g_pads[idx].gc) {
            SDL_GameController *p = g_pads[idx].gc;
            static const struct { SDL_GameControllerButton b; uint16_t bit; } map[] = {
                {SDL_CONTROLLER_BUTTON_DPAD_UP, 0x1}, {SDL_CONTROLLER_BUTTON_DPAD_DOWN, 0x2},
                {SDL_CONTROLLER_BUTTON_DPAD_LEFT, 0x4}, {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, 0x8},
                {SDL_CONTROLLER_BUTTON_START, 0x10}, {SDL_CONTROLLER_BUTTON_BACK, 0x20},
                {SDL_CONTROLLER_BUTTON_LEFTSTICK, 0x40}, {SDL_CONTROLLER_BUTTON_RIGHTSTICK, 0x80},
                {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 0x100}, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 0x200},
                {SDL_CONTROLLER_BUTTON_A, 0x1000}, {SDL_CONTROLLER_BUTTON_B, 0x2000},
                {SDL_CONTROLLER_BUTTON_X, 0x4000}, {SDL_CONTROLLER_BUTTON_Y, 0x8000},
            };
            for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
                if (SDL_GameControllerGetButton(p, map[i].b)) b |= map[i].bit;
            b = maybe_swap_nintendo(b);
            int lta = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
            int rta = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
            lt = lta > 0 ? (uint8_t)(lta >> 7) : 0;
            rt = rta > 0 ? (uint8_t)(rta >> 7) : 0;
            lx = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTX);
            ly = (int16_t)~SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTY);
            rx = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_RIGHTX);
            ry = (int16_t)~SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_RIGHTY);
        } else if (g_pads[idx].joy) {
            read_fallback_joy(g_pads[idx].joy, &b, &lt, &rt, &lx, &ly, &rx, &ry);
        }
        apply_deadzone(&lx, &ly);
        apply_deadzone(&rx, &ry);
        if (g_invert_y) ry = (int16_t)(ry == -32768 ? 32767 : -ry);
        if (b || lt > 20 || rt > 20 || lx || ly || rx || ry) g_phys_active = 1;
    }
    if (idx == 0) {
        b |= g_virt.buttons | skip_tap();
        if (g_virt.lt > lt) lt = g_virt.lt;
        if (g_virt.rt > rt) rt = g_virt.rt;
        if (g_virt.lx || g_virt.ly) { lx = g_virt.lx; ly = g_virt.ly; }
        if (g_virt.rx || g_virt.ry) { rx = g_virt.rx; ry = g_virt.ry; }

        /* Universal handheld shortcut: Select + Start (0x0020 | 0x0010) toggles In-Game Quick Menu */
        {
            static int s_prev_menu_chord = 0;
            static uint32_t s_last_menu_ms = 0;
            int menu_chord = ((b & 0x0030u) == 0x0030u);
            if (menu_chord && !s_prev_menu_chord) {
                uint32_t now = SDL_GetTicks();
                if (now - s_last_menu_ms >= 400u) {
                    extern void ingame_notify_toggle_menu(void);
                    s_last_menu_ms = now;
                    ingame_notify_toggle_menu();
                }
            }
            s_prev_menu_chord = menu_chord;
            if (menu_chord) b &= (uint16_t)~0x0030u;
        }

        /* While In-Game Menu overlay is open, isolate Skyrim from all controller input */
        if (__atomic_load_n(&g_menu_open, __ATOMIC_ACQUIRE)) {
            b = 0; lt = 0; rt = 0; lx = ly = rx = ry = 0;
        } else {
            /* Native Dark Souls Lock-On (R3 = 0x0080 to lock/unlock; Right Stick X flick to switch) */
            extern int lockon_is_enabled(void);
            extern int lockon_is_locked(void);
            extern int lockon_toggle_or_acquire(void);
            extern int lockon_switch_target(int dir);
            static int s_prev_r3 = 0;
            static int s_consume_r3 = 0;
            static int s_flick_armed = 1;
            static uint32_t s_last_switch_ms = 0;

            int r3 = (b & 0x0080u) != 0;
            if (lockon_is_enabled()) {
                if (r3 && !s_prev_r3) {
                    s_consume_r3 = lockon_toggle_or_acquire();
                } else if (!r3) {
                    s_consume_r3 = 0;
                }
                if (s_consume_r3) b &= (uint16_t)~0x0080u;

                if (lockon_is_locked()) {
                    int arx = rx < 0 ? -rx : rx;
                    if (s_flick_armed && arx > 22000) {
                        uint32_t now = SDL_GetTicks();
                        if (now - s_last_switch_ms >= 260u) {
                            lockon_switch_target(rx > 0 ? 1 : -1);
                            s_last_switch_ms = now;
                            s_flick_armed = 0;
                        }
                    } else if (arx < 9500) {
                        s_flick_armed = 1;
                    }
                    /* Suppress manual right-stick camera turn while lock-on tracks the target */
                    rx = 0;
                    ry = 0;
                } else {
                    s_flick_armed = 1;
                }
            } else {
                s_consume_r3 = 0;
                s_flick_armed = 1;
            }
            s_prev_r3 = r3;
        }

        /* In-game handheld combos while holding Select/Back (0x0020):
         * Select+LB = Quicksave (F5), Select+RB = Quickload (F9),
         * Select+Y  = Cycle FPS HUD,  Select+X  = Console (~) + keyboard. */
        {
            static uint16_t s_prev_chord = 0;
            static uint32_t s_last_ms = 0;
            if (g_combos_on && (b & 0x0020u)) {
                uint16_t chord = (uint16_t)(b & (0x0100u | 0x0200u | 0x4000u | 0x8000u));
                uint16_t rising = (uint16_t)(chord & ~s_prev_chord);
                s_prev_chord = chord;
                if (chord) {
                    uint32_t now = SDL_GetTicks();
                    if (rising && (now - s_last_ms >= 350u)) {
                        extern void platform_inject_key(int sdl_scancode, int frames);
                        extern int platform_text_input(int toggle);
                        extern void touch_cycle_fps_mode(void);
                        s_last_ms = now;
                        if (rising & 0x0100u) {
                            platform_inject_key(SDL_SCANCODE_F5, 6);
                            LOG("combo: Select+LB -> Quicksave (F5)");
                        } else if (rising & 0x0200u) {
                            platform_inject_key(SDL_SCANCODE_F9, 6);
                            LOG("combo: Select+RB -> Quickload (F9)");
                        } else if (rising & 0x8000u) {
                            touch_cycle_fps_mode();
                        } else if (rising & 0x4000u) {
                            platform_inject_key(SDL_SCANCODE_GRAVE, 4);
                            platform_text_input(1);
                            LOG("combo: Select+X -> Console (~) + keyboard");
                        }
                    }
                    /* Consume chord buttons so Skyrim doesn't also trigger Wait/Attack/Jump */
                    b &= (uint16_t)~(0x0020u | 0x0100u | 0x0200u | 0x4000u | 0x8000u);
                }
            } else {
                s_prev_chord = 0;
            }
        }
    }
    { /* increment dwPacketNumber whenever ANY button, trigger or stick changes */
        static struct { uint16_t b; uint8_t lt, rt; int16_t lx, ly, rx, ry; } last[4];
        int s = idx & 3;
        if (b != last[s].b || lt != last[s].lt || rt != last[s].rt ||
            lx != last[s].lx || ly != last[s].ly || rx != last[s].rx || ry != last[s].ry) {
            last[s].b = b; last[s].lt = lt; last[s].rt = rt;
            last[s].lx = lx; last[s].ly = ly; last[s].rx = rx; last[s].ry = ry;
            g_packet++;
        }
    }
    M32(g) = g_packet;
    M16(g + 4) = b;
    M8(g + 6) = lt;
    M8(g + 7) = rt;
    M16(g + 8) = (uint16_t)lx;
    M16(g + 10) = (uint16_t)ly;
    M16(g + 12) = (uint16_t)rx;
    M16(g + 14) = (uint16_t)ry;
}

static int connected(uint32_t i) { return i == 0 || (i < 4 && (g_pads[i].gc || g_pads[i].joy)); }

SHIM(XInputGetState) {
    uint32_t i = ARG(0);
    if (!connected(i)) RET(1167, 2);
    fill_state((int)i, ARG(1));
    RET(0, 2);
}
SHIM(XInputSetState) {
    uint32_t i = ARG(0);
    if (!connected(i)) RET(1167, 2);
    if (g_rumble_on && i < 4) {
        static uint16_t s_lo[4], s_hi[4];
        static uint32_t s_ms[4];
        uint16_t lo = M16(ARG(1)), hi = M16(ARG(1) + 2);
        uint32_t now = SDL_GetTicks();
        /* Deduplicate & rate-limit rumble HID/JNI writes (prevents per-frame USB/BT stalls) */
        if (lo != s_lo[i] || hi != s_hi[i] || (lo | hi) && (now - s_ms[i] >= 100u)) {
            s_lo[i] = lo; s_hi[i] = hi; s_ms[i] = now;
            if (g_pads[i].gc) SDL_GameControllerRumble(g_pads[i].gc, lo, hi, 250);
            else if (g_pads[i].joy) SDL_JoystickRumble(g_pads[i].joy, lo, hi, 250);
        }
    }
    RET(0, 2);
}
SHIM(XInputGetCapabilities) {
    uint32_t i = ARG(0);
    if (!connected(i)) RET(1167, 3);
    uint32_t g = ARG(2);
    memset(MEM + g, 0, 20);
    M8(g) = 1;       /* XINPUT_DEVTYPE_GAMEPAD */
    M8(g + 1) = 1;   /* XINPUT_DEVSUBTYPE_GAMEPAD */
    M16(g + 4) = 0xF3FF;
    M8(g + 6) = 0xFF; M8(g + 7) = 0xFF;
    M16(g + 8) = 0xFFC0; M16(g + 10) = 0xFFC0; M16(g + 12) = 0xFFC0; M16(g + 14) = 0xFFC0;
    M16(g + 16) = 0xFF; M16(g + 18) = 0xFF;
    RET(0, 3);
}

int input_pad_count(void) {
    int n = 1;
    while (n < 4 && (g_pads[n].gc || g_pads[n].joy)) n++;
    return n;
}

#ifdef GAME_BATMAN
void f_51E280(CPU *c) {
    RETC(M32(ARG(0)) == 0x028E045Eu);
}
#endif

static const ShimDef defs[] = {
    {"XINPUT1_3.dll", "#2", shim_XInputGetState},
    {"XINPUT1_3.dll", "#3", shim_XInputSetState},
    {"XINPUT1_3.dll", "#4", shim_XInputGetCapabilities},
    {"XINPUT1_3.dll", "XInputGetState", shim_XInputGetState},
    {"XINPUT1_3.dll", "XInputSetState", shim_XInputSetState},
    {"XINPUT1_3.dll", "XInputGetCapabilities", shim_XInputGetCapabilities},
    {NULL, NULL, NULL}
};

void input_init(void) { rt_register_shims(defs); }
