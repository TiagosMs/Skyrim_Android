/* Native ARM64 Dark Souls / Elden Ring style Lock-On for Skyrim LE (1.9.32.0.8).
 * Zero SKSE / zero guest code execution: reads/writes verified TESV.exe 1.9.32
 * memory structures directly in MEM on the main game thread.
 *
 * Verified TESV.exe 1.9.32.0.8 globals & offsets (from gen/*.c):
 *   0x01B2E8E4  g_thePlayer (PlayerCharacter*)
 *   0x012E7288  g_playerCamera (PlayerCamera*: +0x20 state, +0x6C states[0..12], +0x90 ThirdPerson2)
 *   0x012E32E8  g_processLists (ProcessLists*: +0x28 highActorHandles.data, +0x30 count)
 *   0x01310638  g_handleTable (8-byte slots: +0 flags, +4 rawPtr -> refr = rawPtr - 0x14)
 *   0x012E3548  g_menuManager (UI*: +0xC8 numPauseGame, +0xD8 numStopCrosshair, +0xE0 menuMode)
 *   0x01B3EA10  g_worldToCamMatrix (row-major float[4][4])
 *   TESForm:    +0x08 flags (0x20 deleted, 0x800 disabled), +0x12 formType (0x3E = Character)
 *   TESObjectREFR: +0x18 handleRefFlags (idx == >>11), +0x28 rot(x,y,z), +0x34 pos(x,y,z)
 *   Actor:      +0x68 actorState.flags04 (lifeState = (>>21)&0xF; dead = 1,2,5,7),
 *               +0x7C flags1 (bit 26 = PlayerTeammate),
 *               +0x88 processManager -> +0x04 middle -> +0xE8 bound (+0x0C center, +0x18 halfExt),
 *               +0xD8 combatController (inCombat iff non-null && M8(cc+0x2B) == 0)
 *   ThirdPersonState: +0xAC freeRotation.x (yaw), +0xB0 freeRotation.y (pitch)
 */
extern "C" {
#include "rt.h"
}
#include <cmath>
#include <cstdint>
#include <mutex>
#include <time.h>

#ifdef GAME_SKYRIM

namespace {

constexpr uint32_t ADDR_THE_PLAYER      = 0x01B2E8E4u;
constexpr uint32_t ADDR_PLAYER_CAMERA   = 0x012E7288u;
constexpr uint32_t ADDR_PROCESS_LISTS   = 0x012E32E8u;
constexpr uint32_t ADDR_HANDLE_FLAGS    = 0x01310638u;
constexpr uint32_t ADDR_HANDLE_PTRS     = 0x0131063Cu;
constexpr uint32_t ADDR_MENU_MANAGER    = 0x012E3548u;
constexpr uint32_t ADDR_WORLD_TO_CAM    = 0x01B3EA10u;

constexpr float PI_F  = 3.14159265358979323846f;
constexpr float TAU_F = 6.28318530717958647692f;

constexpr float MAX_ACQUIRE_COMBAT_DIST = 2500.0f; // ~36 m
constexpr float MAX_ACQUIRE_PEACE_DIST  = 1450.0f; // ~21 m (aimed directly at target)
constexpr float MAX_HOLD_DIST           = 2900.0f; // ~41 m hysteresis
constexpr float MIN_TARGET_DIST         = 22.0f;

std::mutex g_lock;
volatile int g_enabled = 1;
uint32_t g_locked_handle = 0;
uint64_t g_last_tick_ns = 0;

static inline bool valid_ptr(uint32_t p) {
    return p >= 0x00010000u && p < 0xFF000000u && ((p & 3u) == 0);
}

static inline uint64_t now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static inline float wrap_pi(float a) {
    while (a > PI_F) a -= TAU_F;
    while (a < -PI_F) a += TAU_F;
    return a;
}

static inline float wrap_2pi(float a) {
    a = fmodf(a, TAU_F);
    if (a < 0.0f) a += TAU_F;
    return a;
}

static inline bool finite3(float x, float y, float z) {
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
}

static uint32_t lookup_refr(uint32_t handle) {
    if (!handle || !MEM) return 0;
    uint32_t idx = handle & 0xFFFFFu;
    uint32_t gen = handle & 0x3F00000u;
    uint32_t flags = M32(idx * 8u + ADDR_HANDLE_FLAGS);
    if (!(flags & 0x4000000u) || (flags & 0x3F00000u) != gen) return 0;
    uint32_t raw = M32(idx * 8u + ADDR_HANDLE_PTRS);
    if (!valid_ptr(raw) || raw < 0x14u) return 0;
    uint32_t refr = raw - 0x14u;
    if (!valid_ptr(refr)) return 0;
    if ((M32(refr + 0x18u) >> 11) != idx) return 0;
    return refr;
}

static bool actor_is_dead(uint32_t actor) {
    uint32_t ls = (M32(actor + 0x68u) >> 21) & 0xFu;
    return (ls == 1u || ls == 2u || ls == 5u || ls == 7u);
}

static bool actor_is_in_combat(uint32_t actor) {
    uint32_t cc = M32(actor + 0xD8u);
    return valid_ptr(cc) && (M8(cc + 0x2Bu) == 0u);
}

static bool actor_is_teammate(uint32_t actor) {
    return ((M32(actor + 0x7Cu) >> 26) & 1u) != 0;
}

static bool world_to_screen(float x, float y, float z, float *out_sx, float *out_sy) {
    float m[16];
    for (int i = 0; i < 16; i++) m[i] = MF32(ADDR_WORLD_TO_CAM + (uint32_t)(i * 4));
    float w = m[12] * x + m[13] * y + m[14] * z + m[15];
    if (!std::isfinite(w) || w <= 1.0f) return false;
    float invW = 1.0f / w;
    float nx = (m[0] * x + m[1] * y + m[2] * z + m[3]) * invW;
    float ny = (m[4] * x + m[5] * y + m[6] * z + m[7]) * invW;
    if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
    *out_sx = 0.5f * (nx + 1.0f);
    *out_sy = 0.5f * (1.0f - ny);
    return true;
}

static void actor_aim_pos(uint32_t actor, float *tx, float *ty, float *tz) {
    float x = MF32(actor + 0x34u);
    float y = MF32(actor + 0x38u);
    float z = MF32(actor + 0x3Cu);
    float z_off = 82.0f; // default humanoid chest height

    // Exact creature/NPC torso height from ActorProcessManager->middle->bound (f_6A9630 / f_71FA30)
    uint32_t pm = M32(actor + 0x88u);
    if (valid_ptr(pm)) {
        uint32_t mid = M32(pm + 0x04u);
        if (valid_ptr(mid)) {
            uint32_t bnd = M32(mid + 0xE8u);
            if (valid_ptr(bnd)) {
                float cz = MF32(bnd + 0x14u);
                float hz = MF32(bnd + 0x20u);
                if (std::isfinite(cz) && std::isfinite(hz) && hz > 5.0f && hz < 400.0f) {
                    float cand = cz + hz * 0.25f;
                    if (cand >= 22.0f && cand <= 250.0f) z_off = cand;
                }
            }
        }
    }
    *tx = x;
    *ty = y;
    *tz = z + z_off;
}

static bool is_menu_or_paused() {
    if (!MEM) return true;
    uint32_t mm = M32(ADDR_MENU_MANAGER);
    if (!valid_ptr(mm)) return true;
    if (M32(mm + 0xC8u) > 0u) return true; // numPauseGame
    if (M32(mm + 0xD8u) > 0u) return true; // numStopCrosshairUpdate
    if (M8(mm + 0xE0u) != 0u) return true; // menuMode
    return false;
}

static bool is_camera_playable(uint32_t cam) {
    uint32_t st = M32(cam + 0x20u);
    if (!valid_ptr(st)) return false;
    // Allow FirstPerson (0), ThirdPerson2 (9), Horse (10), Dragon (12)
    return (st == M32(cam + 0x6Cu) ||
            st == M32(cam + 0x90u) ||
            st == M32(cam + 0x94u) ||
            st == M32(cam + 0x9Cu));
}

static bool get_player_and_camera(uint32_t *out_player, uint32_t *out_cam) {
    if (!MEM) return false;
    uint32_t player = M32(ADDR_THE_PLAYER);
    uint32_t cam = M32(ADDR_PLAYER_CAMERA);
    if (!valid_ptr(player) || !valid_ptr(cam)) return false;
    if (M8(player + 0x12u) != 0x3Eu) return false;
    if (actor_is_dead(player)) return false;
    if (!is_camera_playable(cam)) return false;
    *out_player = player;
    *out_cam = cam;
    return true;
}

static bool validate_actor_target(uint32_t actor, uint32_t player, float max_dist, float *out_dist) {
    if (!valid_ptr(actor) || actor == player) return false;
    if (M8(actor + 0x12u) != 0x3Eu) return false; // kFormType_Character
    if ((M32(actor + 0x08u) & 0x820u) != 0u) return false; // deleted | disabled
    if (actor_is_dead(actor)) return false;
    if (actor_is_teammate(actor)) return false;

    float px = MF32(player + 0x34u), py = MF32(player + 0x38u), pz = MF32(player + 0x3Cu);
    float ax = MF32(actor + 0x34u),  ay = MF32(actor + 0x38u),  az = MF32(actor + 0x3Cu);
    if (!finite3(px, py, pz) || !finite3(ax, ay, az)) return false;
    float dx = ax - px, dy = ay - py, dz = az - pz;
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(dist) || dist < MIN_TARGET_DIST || dist > max_dist) return false;
    if (out_dist) *out_dist = dist;
    return true;
}

static uint32_t find_best_target_locked(uint32_t player, int switch_dir, float ref_sx, float ref_sy) {
    uint32_t pl = M32(ADDR_PROCESS_LISTS);
    if (!valid_ptr(pl)) return 0;
    uint32_t data = M32(pl + 0x28u);
    uint32_t count = M32(pl + 0x30u);
    if (!valid_ptr(data) || count == 0u) return 0;
    if (count > 256u) count = 256u;

    uint32_t best_handle = 0;
    float best_score = 1e9f;
    bool any_combat_found = false;

    // Two-pass priority when switching or acquiring: combat enemies beat peaceful NPCs
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && any_combat_found) break;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t handle = M32(data + i * 4u);
            if (!handle || (switch_dir != 0 && handle == g_locked_handle)) continue;
            uint32_t actor = lookup_refr(handle);
            float dist = 0.0f;
            float max_d = (pass == 0) ? MAX_ACQUIRE_COMBAT_DIST : MAX_ACQUIRE_PEACE_DIST;
            if (!validate_actor_target(actor, player, max_d, &dist)) continue;

            bool combat = actor_is_in_combat(actor);
            if (pass == 0 && !combat) continue;
            if (pass == 1 && combat) continue;

            float tx, ty, tz, sx, sy;
            actor_aim_pos(actor, &tx, &ty, &tz);
            if (!world_to_screen(tx, ty, tz, &sx, &sy)) continue;
            if (sx < 0.05f || sx > 0.95f || sy < 0.05f || sy > 0.95f) continue;

            float score = 0.0f;
            if (switch_dir == 0) {
                float cx = sx - 0.5f, cy = sy - 0.5f;
                float center_d = sqrtf(cx * cx + cy * cy);
                // Out of combat: only lock onto an NPC/creature you're clearly aiming near,
                // so R3 still works as normal 1st/3rd person toggle in towns!
                if (!combat && center_d > 0.24f) continue;
                score = center_d * 3.0f + (dist / MAX_ACQUIRE_COMBAT_DIST) * 0.65f;
            } else {
                float dx_s = sx - ref_sx;
                if (switch_dir > 0 && dx_s <= 0.025f) continue;
                if (switch_dir < 0 && dx_s >= -0.025f) continue;
                score = fabsf(dx_s) + fabsf(sy - ref_sy) * 0.35f + (dist / MAX_ACQUIRE_COMBAT_DIST) * 0.15f;
            }

            if (pass == 0) any_combat_found = true;
            if (score < best_score) {
                best_score = score;
                best_handle = handle;
            }
        }
    }
    return best_handle;
}

} // namespace

extern "C" {

void lockon_set_enabled(int on) {
    int v = on ? 1 : 0;
    __atomic_store_n(&g_enabled, v, __ATOMIC_RELEASE);
    if (!v) {
        std::lock_guard<std::mutex> lk(g_lock);
        g_locked_handle = 0;
    }
}

int lockon_is_enabled(void) {
    return __atomic_load_n(&g_enabled, __ATOMIC_ACQUIRE);
}

int lockon_is_locked(void) {
    if (!lockon_is_enabled()) return 0;
    std::lock_guard<std::mutex> lk(g_lock);
    return g_locked_handle != 0;
}

void lockon_clear(void) {
    std::lock_guard<std::mutex> lk(g_lock);
    g_locked_handle = 0;
}

/* Called on R3 press from input.c.
 * Returns 1 if R3 was consumed (either unlocked an active lock OR locked onto a target).
 * Returns 0 if not locked and no valid target was in view (R3 passes through to Skyrim). */
int lockon_toggle_or_acquire(void) {
    if (!lockon_is_enabled() || is_menu_or_paused()) return 0;
    std::lock_guard<std::mutex> lk(g_lock);
    if (g_locked_handle != 0) {
        g_locked_handle = 0;
        LOG("lockon: unlocked");
        return 1;
    }
    uint32_t player = 0, cam = 0;
    if (!get_player_and_camera(&player, &cam)) return 0;
    uint32_t h = find_best_target_locked(player, 0, 0.5f, 0.5f);
    if (h != 0) {
        g_locked_handle = h;
        g_last_tick_ns = now_ns();
        LOG("lockon: acquired handle=0x%08X", h);
        return 1;
    }
    return 0;
}

int lockon_switch_target(int dir) {
    if (!lockon_is_enabled() || dir == 0 || is_menu_or_paused()) return 0;
    std::lock_guard<std::mutex> lk(g_lock);
    if (g_locked_handle == 0) return 0;
    uint32_t player = 0, cam = 0;
    if (!get_player_and_camera(&player, &cam)) return 0;

    float ref_sx = 0.5f, ref_sy = 0.5f;
    uint32_t cur = lookup_refr(g_locked_handle);
    if (valid_ptr(cur)) {
        float tx, ty, tz;
        actor_aim_pos(cur, &tx, &ty, &tz);
        world_to_screen(tx, ty, tz, &ref_sx, &ref_sy);
    }
    uint32_t next_h = find_best_target_locked(player, dir, ref_sx, ref_sy);
    if (next_h != 0) {
        g_locked_handle = next_h;
        LOG("lockon: switched %s -> handle=0x%08X", dir > 0 ? "right" : "left", next_h);
        return 1;
    }
    return 0;
}

/* Called once per rendered frame on the main thread from touch_draw().
 * Updates smooth camera + character tracking and returns 1 with screen reticle [0..1] if locked. */
int lockon_tick(float *out_sx, float *out_sy) {
    if (!lockon_is_enabled()) return 0;
    std::lock_guard<std::mutex> lk(g_lock);
    if (g_locked_handle == 0) return 0;

    uint64_t now = now_ns();
    float dt = (g_last_tick_ns != 0 && now > g_last_tick_ns)
            ? (float)(now - g_last_tick_ns) * 1e-9f : (1.0f / 30.0f);
    g_last_tick_ns = now;
    if (dt < 0.004f) dt = 0.004f;
    if (dt > 0.055f) dt = 0.055f;

    // Pause tracking & hide reticle cleanly while menus/inventory/dialogue are open
    if (is_menu_or_paused()) return 0;

    uint32_t player = 0, cam = 0;
    if (!get_player_and_camera(&player, &cam)) {
        g_locked_handle = 0;
        return 0;
    }

    uint32_t target = lookup_refr(g_locked_handle);
    float dist = 0.0f;
    if (!validate_actor_target(target, player, MAX_HOLD_DIST, &dist)) {
        // Target died, despawned, or left range: try immediate auto-switch to next nearby combat enemy!
        uint32_t next_h = find_best_target_locked(player, 0, 0.5f, 0.5f);
        uint32_t next_a = lookup_refr(next_h);
        if (next_h != 0 && valid_ptr(next_a) && actor_is_in_combat(next_a)) {
            g_locked_handle = next_h;
            target = next_a;
            LOG("lockon: target lost -> auto-switched to handle=0x%08X", next_h);
        } else {
            g_locked_handle = 0;
            return 0;
        }
    }

    float px = MF32(player + 0x34u), py = MF32(player + 0x38u), pz = MF32(player + 0x3Cu);
    float tx, ty, tz;
    actor_aim_pos(target, &tx, &ty, &tz);

    float dx = tx - px;
    float dy = ty - py;
    float dz = tz - (pz + 98.0f);
    float horiz = sqrtf(dx * dx + dy * dy);

    if (horiz >= 16.0f) {
        float desired_yaw = wrap_2pi(atan2f(dx, dy));
        float desired_pitch = -atan2f(dz, horiz) + 0.055f;
        if (desired_pitch < -1.05f) desired_pitch = -1.05f;
        if (desired_pitch >  1.05f) desired_pitch =  1.05f;

        float cur_yaw = MF32(player + 0x30u);
        float cur_pitch = MF32(player + 0x28u);
        if (std::isfinite(cur_yaw) && std::isfinite(cur_pitch)) {
            float ay = 1.0f - expf(-15.0f * dt);
            float ap = 1.0f - expf(-11.0f * dt);
            float dyaw = wrap_pi(desired_yaw - cur_yaw);
            float new_yaw = wrap_2pi(cur_yaw + dyaw * ay);
            float new_pitch = cur_pitch + (desired_pitch - cur_pitch) * ap;
            if (new_pitch < -1.05f) new_pitch = -1.05f;
            if (new_pitch >  1.05f) new_pitch =  1.05f;
            MF32(player + 0x30u) = new_yaw;
            MF32(player + 0x28u) = new_pitch;
        }
    }

    // If ThirdPersonState is active, smoothly align camera free-orbit offset back behind player
    uint32_t st = M32(cam + 0x20u);
    uint32_t tp = M32(cam + 0x90u);
    if (valid_ptr(st) && st == tp) {
        float decay = expf(-16.0f * dt);
        float fx = MF32(tp + 0xACu);
        float fy = MF32(tp + 0xB0u);
        if (std::isfinite(fx)) MF32(tp + 0xACu) = (fabsf(fx) < 0.002f) ? 0.0f : (fx * decay);
        if (std::isfinite(fy)) MF32(tp + 0xB0u) = (fabsf(fy) < 0.002f) ? 0.0f : (fy * decay);
    }

    float sx = 0.5f, sy = 0.5f;
    if (world_to_screen(tx, ty, tz, &sx, &sy) &&
        sx >= -0.05f && sx <= 1.05f && sy >= -0.05f && sy <= 1.05f) {
        if (out_sx) *out_sx = sx;
        if (out_sy) *out_sy = sy;
        return 1;
    }
    return 0;
}

} // extern "C"

#else
extern "C" {
void lockon_set_enabled(int) {}
int  lockon_is_enabled(void) { return 0; }
int  lockon_is_locked(void) { return 0; }
void lockon_clear(void) {}
int  lockon_toggle_or_acquire(void) { return 0; }
int  lockon_switch_target(int) { return 0; }
int  lockon_tick(float *, float *) { return 0; }
}
#endif
