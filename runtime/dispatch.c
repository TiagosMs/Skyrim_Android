#define _GNU_SOURCE
/* Indirect call/jump dispatch, host<->guest call bridging, and traps. */
#include "rt.h"
#include "rt_table.h"
#ifdef GAME_SKYRIM
#include "skyrim_build_defaults.h"
#endif
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef LB_PGO_GEN
#include <dlfcn.h>
#endif

unsigned rt_module_count(unsigned m);

#define MAX_THUNKS 8192
static struct { ShimFn fn; const char *name; } g_thunks[MAX_THUNKS];
static FnEntry g_thunk_entries[MAX_THUNKS];
static uint32_t g_nthunks;
static pthread_mutex_t g_thunk_lock = PTHREAD_MUTEX_INITIALIZER;

uint32_t rt_thunk(ShimFn fn, const char *name) {
    pthread_mutex_lock(&g_thunk_lock);
    if (g_nthunks >= MAX_THUNKS) rt_fatal("out of thunks");
    uint32_t i = g_nthunks;
    uint32_t addr = GUEST_THUNK_BASE + i * 4;
    g_thunks[i].fn = fn;
    g_thunks[i].name = name;
    g_thunk_entries[i].addr = addr;
    g_thunk_entries[i].fn = fn;
    __atomic_store_n(&g_nthunks, i + 1, __ATOMIC_RELEASE);  /* entry visible before the count */
    pthread_mutex_unlock(&g_thunk_lock);
    return addr;
}

const char *rt_thunk_name(uint32_t a) {
    if (a >= GUEST_THUNK_BASE && (a - GUEST_THUNK_BASE) / 4 < __atomic_load_n(&g_nthunks, __ATOMIC_ACQUIRE)) return g_thunks[(a - GUEST_THUNK_BASE) / 4].name;
    return NULL;
}

/* 2-way set-associative 32K-entry cache in front of the sorted function table.
 * Both ways share a 16-byte pair in one L2 cache line, eliminating conflict thrashing
 * at polymorphic C++ virtual call sites. */
#define CACHE_BITS 14
static const FnEntry *g_cache[1 << CACHE_BITS][2];

static const FnEntry *lookup_entry(uint32_t a) {
    /* 94%+ of Skyrim functions are 16-byte aligned; multiplicative hash avoids collisions */
    unsigned h = ((a >> 4) * 2654435761u) >> (32 - CACHE_BITS);
    const FnEntry *e0 = __atomic_load_n(&g_cache[h][0], __ATOMIC_RELAXED);
    if (__builtin_expect(e0 && e0->addr == a, 1)) return e0;
    const FnEntry *e1 = __atomic_load_n(&g_cache[h][1], __ATOMIC_RELAXED);
    if (__builtin_expect(e1 && e1->addr == a, 1)) return e1;
    for (unsigned m = 0; m < g_nmodules; m++) {
        const FnEntry *t = g_modules[m].table;
        unsigned n = rt_module_count(m);
        if (!n || a < t[0].addr || a > t[n - 1].addr) continue;
        unsigned lo = 0, hi = n;
        while (lo < hi) {
            unsigned mid = (lo + hi) / 2;
            if (t[mid].addr < a) lo = mid + 1;
            else hi = mid;
        }
        if (lo < n && t[lo].addr == a) {
            __atomic_store_n(&g_cache[h][1], e0, __ATOMIC_RELAXED);
            __atomic_store_n(&g_cache[h][0], &t[lo], __ATOMIC_RELAXED);
            return &t[lo];
        }
    }
    return NULL;
}
static GuestFn lookup(uint32_t a) {
    const FnEntry *e = lookup_entry(a);
    return e ? e->fn : NULL;
}

#if defined(__aarch64__) && defined(LB_REG_ABI)
extern void rt_enter_lifted(CPU *c, uint8_t *mem, void (*fn)(void));
static inline void invoke_lifted(CPU *c, GuestFn fn) {
    rt_enter_lifted(c, MEM, (void (*)(void))fn);
}
#else
static inline void invoke_lifted(CPU *c, GuestFn fn) { fn(c); }
#endif

/* Watchdog bookkeeping: 64-byte cache-line aligned per thread to eliminate cross-core false sharing. */
#define WD_MAX 64
typedef struct __attribute__((aligned(64))) {
    const char *name;
    uint32_t ret, calls, tid, gtid, esi, ebx, esp;
    pthread_t th;
} WdSlot;
static WdSlot g_wd[WD_MAX];
static int g_wd_n;
static __thread int t_wd = -1;

static inline void wd_note(CPU *c, const char *name) {
    if (__builtin_expect(t_wd < 0, 0)) {
        t_wd = __atomic_fetch_add(&g_wd_n, 1, __ATOMIC_RELAXED);
        if (t_wd >= WD_MAX) t_wd = WD_MAX - 1;
        g_wd[t_wd].tid = (uint32_t)gettid();
        g_wd[t_wd].th = pthread_self();
    }
    WdSlot *s = &g_wd[t_wd];
    uint32_t cnt = ++s->calls;
    if ((cnt & 63u) == 1u) {
        s->name = name;
        s->ret = M32(c->r[4]);
        s->esi = c->r[6];
        s->ebx = c->r[3];
        s->esp = c->r[4];
        s->gtid = M32(c->fs_base + 0x24);
    }
}

/* MSVC RTTI class name of a guest object, or "?" */
static const char *rtti_name(uint32_t obj) {
    if (obj < 0x10000 || obj >= 0xFFFF0000u) return "?";
    uint32_t vt = M32(obj);
    if (vt < 0x400000 || vt >= 0x2000000) return "?";
    uint32_t col = M32(vt - 4);
    if (col < 0x400000 || col >= 0x2000000) return "?";
    uint32_t td = M32(col + 12);
    if (td < 0x400000 || td >= 0x2000000) return "?";
    return (const char *)(MEM + td + 8);
}

#ifndef __ANDROID__
#include <execinfo.h>
#include <signal.h>
/* desktop: SIGUSR2 makes a thread print its host backtrace (guest call chain) */
static void wd_bt(int sig) {
    (void)sig;
    void *bt[48];
    int n = backtrace(bt, 48);
    char hdr[64];
    int l = snprintf(hdr, sizeof hdr, "--- backtrace tid %d\n", (int)gettid());
    write(2, hdr, l);
    backtrace_symbols_fd(bt, n, 2);
}
#endif

static void *wd_thread(void *arg) {
    (void)arg;
    { extern void rt_pin_background_thread(void); rt_pin_background_thread(); }
    uint32_t last[WD_MAX] = {0}, still[WD_MAX] = {0};
    extern int platform_frame_count(void);
    int lastf = -1;
    for (int tick = 1;; tick++) {
        sleep(5);
        int n = g_wd_n < WD_MAX ? g_wd_n : WD_MAX, f = platform_frame_count();
        int report = tick % 6 == 0 || f == lastf;  /* every 30 s, or every 5 s while no frame is presented */
        for (int i = 0; i < n; i++) {
            uint32_t k = g_wd[i].calls;
            still[i] = k == last[i] ? still[i] + 5 : 0;
            last[i] = k;
        }
        if (report && (f == lastf || tick % 6 == 0)) {
            LOG("watchdog %ds: frames %d%s", tick * 5, f, f == lastf ? " (no new frames)" : "");
            if (tick % 6 == 0) { extern void prof_report(void), cpu_report(void); prof_report(); cpu_report(); }
#ifdef LB_PGO_GEN
            if (tick % 6 == 0 && f > 100) {
                extern int __llvm_profile_write_file(void) __attribute__((weak));
                int rc_main = __llvm_profile_write_file ? __llvm_profile_write_file() : -99;
                int (*fn_dxvk)(void) = (int (*)(void))dlsym(RTLD_DEFAULT, "dxvk_pgo_flush");
                int rc_dxvk = fn_dxvk ? fn_dxvk() : -99;
                LOG("pgo: flushed profile data (main=%d, dxvk=%d, frames=%d)", rc_main, rc_dxvk, f);
            }
#endif
            for (int i = 0; i < n; i++)
            {
                uint32_t e = g_wd[i].esi, ok = e >= 0x10000 && e < 0xFFFFFFF0u;
                LOG("  thread %d (tid %u, guest %u): last %s from %08x, %u calls%s; esi %08x [%08x %08x]",
                    i, g_wd[i].tid, g_wd[i].gtid, g_wd[i].name ? g_wd[i].name : "-", g_wd[i].ret, g_wd[i].calls,
                    still[i] >= 10 ? " (idle)" : "", e, ok ? M32(e) : 0, ok ? M32(e + 4) : 0);
#ifdef GAME_SKYRIM
                if (SKYRIM_BUILD_PE_TIMESTAMP == 0x51437CE5u && g_wd[i].ret == 0x5A1A30u) {  /* task wait loop: arg0 -> task, ebx = manager */
                    uint32_t fr = g_wd[i].esp + 8, pp = M32(fr + 0x18), t = pp >= 0x10000 ? M32(pp) : 0;
                    LOG("    waits on task %08x (%s) state %08x, arg1 %d, manager %08x (%s), flag %d", t, rtti_name(t),
                        t >= 0x10000 ? M32(t + 0x10) : 0, M8(fr + 0x1C), g_wd[i].ebx, rtti_name(g_wd[i].ebx), M8(0x1B41078));
                }
#endif
            }
            fflush(stderr);
        }
#ifndef __ANDROID__
        if (tick == 26) {
#ifdef GAME_SKYRIM
            if (SKYRIM_BUILD_PE_TIMESTAMP == 0x51437CE5u) LOG("io guard 0x1B97ED8 = %d", M8(0x1B97ED8));
#endif
            signal(SIGUSR2, wd_bt);
            for (int i = 0; i < n; i++)
                if (still[i] < 10) { pthread_kill(g_wd[i].th, SIGUSR2); usleep(200000); }
        }
#endif
        lastf = f;
    }
    return NULL;
}

void rt_watchdog_start(void) {
    pthread_t th;
    pthread_create(&th, NULL, wd_thread, NULL);
    pthread_detach(th);
}

void rt_call(CPU *c, uint32_t t) {
    if (t >= GUEST_THUNK_BASE) {
        uint32_t i = (t - GUEST_THUNK_BASE) / 4;
        if (i < __atomic_load_n(&g_nthunks, __ATOMIC_ACQUIRE)) {
            wd_note(c, g_thunks[i].name);
            TRACE("-> %s", g_thunks[i].name);
            if (!g_thunks[i].fn)
                rt_fatal("unimplemented import %s (called from %08x)", g_thunks[i].name, M32(c->r[4]));
            g_thunks[i].fn(c);
            return;
        }
    }
    GuestFn fn = lookup(t);
    if (!fn) {
        uint32_t ret = M32(c->r[4]), esp = c->r[4];
        uint32_t a0 = M32(esp + 4);
        fprintf(stderr, "bad call: esp=%08x args %08x %08x %08x %08x\n", esp, a0, M32(esp + 8), M32(esp + 12), M32(esp + 16));
        if (a0 >= 0x10000) {
            uint32_t vt = M32(a0);
            fprintf(stderr, "  [arg0] = %08x %08x %08x %08x\n", vt, M32(a0 + 4), M32(a0 + 8), M32(a0 + 12));
            if (vt >= 0x10000) fprintf(stderr, "  vtbl: %08x %08x %08x ... [19]=%08x\n", M32(vt), M32(vt + 4), M32(vt + 8), M32(vt + 0x4c));
        }
        rt_fatal("no recompiled code at %08x (return address %08x)", t, ret);
    }
    invoke_lifted(c, fn);
}

/* Indirect call from recompiled code with a per-call-site cache: caches BOTH
 * recompiled functions AND resolved Win32/D3D9 thunks (immutable once created)
 * so hot COM/IAT sites bypass rt_call() and wd_note() completely. */
void rt_call_ic(CPU *c, uint32_t t, const FnEntry **cache) {
    if (t >= GUEST_THUNK_BASE) {
        uint32_t i = (t - GUEST_THUNK_BASE) / 4;
        if (i < __atomic_load_n(&g_nthunks, __ATOMIC_ACQUIRE) && g_thunk_entries[i].fn) {
            const FnEntry *e = &g_thunk_entries[i];
            __atomic_store_n(cache, e, __ATOMIC_RELAXED);
            e->fn(c);
            return;
        }
    } else {
        const FnEntry *e = lookup_entry(t);
        if (e) {
            __atomic_store_n(cache, e, __ATOMIC_RELAXED);
            invoke_lifted(c, e->fn);
            return;
        }
    }
    rt_call(c, t);
}

/* 2-entry polymorphic inline cache miss handler (rotates c0 -> c1, installs new entry in c0). */
void rt_call_ic2(CPU *c, uint32_t t, const FnEntry **c0, const FnEntry **c1) {
    if (t >= GUEST_THUNK_BASE) {
        uint32_t i = (t - GUEST_THUNK_BASE) / 4;
        if (i < __atomic_load_n(&g_nthunks, __ATOMIC_ACQUIRE) && g_thunk_entries[i].fn) {
            const FnEntry *e = &g_thunk_entries[i];
            const FnEntry *prev = __atomic_load_n(c0, __ATOMIC_RELAXED);
            if (prev && prev != e) __atomic_store_n(c1, prev, __ATOMIC_RELAXED);
            __atomic_store_n(c0, e, __ATOMIC_RELAXED);
            e->fn(c);
            return;
        }
    } else {
        const FnEntry *e = lookup_entry(t);
        if (e) {
            const FnEntry *prev = __atomic_load_n(c0, __ATOMIC_RELAXED);
            if (prev && prev != e) __atomic_store_n(c1, prev, __ATOMIC_RELAXED);
            __atomic_store_n(c0, e, __ATOMIC_RELAXED);
            invoke_lifted(c, e->fn);
            return;
        }
    }
    rt_call(c, t);
}

uint32_t rt_invoke(CPU *c, uint32_t fn, int nargs, const uint32_t *args) {
    uint32_t saved_esp = c->r[4];
    for (int i = nargs - 1; i >= 0; i--) {
        c->r[4] -= 4;
        M32(c->r[4]) = args[i];
    }
    c->r[4] -= 4;
    M32(c->r[4]) = 0xFEEDF00Du; /* fake return address */
    rt_call(c, fn);
    /* works for both stdcall (callee popped) and cdecl (we restore) */
    c->r[4] = saved_esp;
    return c->r[0];
}

void rt_unimpl(CPU *c, uint32_t addr, const char *what) {
    rt_fatal("unimplemented instruction '%s' at %08x", what, addr);
}

void rt_int3(CPU *c, uint32_t addr) {
    rt_fatal("int3 at %08x", addr);
}

void rt_cpuid(CPU *c, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
    uint32_t leaf = *eax;
    if (leaf == 0) {
        *eax = 1;
        memcpy(ebx, "Genu", 4);
        memcpy(edx, "ineI", 4);
        memcpy(ecx, "ntel", 4);
    } else if (leaf == 1) {
        *eax = 0x00000F29; /* a Pentium 4 */
        *ebx = 0;
        *ecx = 0;
        *edx = (1u << 0) | (1u << 4) | (1u << 15) | (1u << 23) | (1u << 25) | (1u << 26); /* fpu tsc cmov mmx sse sse2 */
    } else {
        *eax = *ebx = *ecx = *edx = 0;
    }
}

uint64_t rt_rdtsc(void) {
#if defined(__aarch64__)
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
#endif
}
