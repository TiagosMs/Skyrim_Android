/* KERNEL32 shims: threads, TLS, sync objects, files, heap, time, locale. */
#define _GNU_SOURCE
#include "game.h"
#include "rt.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <sched.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#ifdef __linux__
#include <linux/futex.h>
#endif
#include <time.h>
#include <unistd.h>

#define ERROR_FILE_NOT_FOUND 2
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_ACCESS_DENIED 5
#define ERROR_INVALID_HANDLE 6
#define ERROR_NO_MORE_FILES 18
#define ERROR_ALREADY_EXISTS 183
#define INVALID_HANDLE 0xFFFFFFFFu
#define WAIT_TIMEOUT 0x102u

/* ===================== handles ===================== */
struct HObj { int type; void *obj; };
#define MAX_HANDLES 4096
static struct HObj g_handles[MAX_HANDLES];
static pthread_mutex_t g_hlock = PTHREAD_MUTEX_INITIALIZER;

uint32_t h_new(int type, void *obj) {
    pthread_mutex_lock(&g_hlock);
    for (int i = 1; i < MAX_HANDLES; i++)
        if (g_handles[i].type == H_FREE) {
            g_handles[i].obj = obj;
            __atomic_store_n(&g_handles[i].type, type, __ATOMIC_RELEASE);  /* obj visible before the type */
            pthread_mutex_unlock(&g_hlock);
            return 0x1000u + i * 4;
        }
    pthread_mutex_unlock(&g_hlock);
    rt_fatal("out of handles");
}

static struct HObj *h_slot(uint32_t h) {
    if (h < 0x1000u || ((h - 0x1000u) & 3)) return NULL;
    uint32_t i = (h - 0x1000u) / 4;
    if (i >= MAX_HANDLES || __atomic_load_n(&g_handles[i].type, __ATOMIC_ACQUIRE) == H_FREE) return NULL;
    return &g_handles[i];
}

void *h_get(uint32_t h, int type) {
    struct HObj *s = h_slot(h);
    return s && (type < 0 || s->type == type) ? s->obj : NULL;
}

/* ===================== waitable objects ===================== */
typedef struct {
    int kind;          /* H_EVENT, H_MUTEX, H_SEM, H_THREAD */
    int signaled;
    int manual;
    int count, max;    /* semaphores */
    uint32_t owner;    /* mutex owner thread id */
    int recursion;
    int refs;
} Waitable;

static pthread_mutex_t g_wlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wcond = PTHREAD_COND_INITIALIZER;  /* suspended threads only */

/* A blocked wait: each thread has its own condition variable, and a signal
 * wakes only the threads waiting on that object. (One shared condition
 * variable woke every waiting thread on every SetEvent/ReleaseSemaphore, and
 * bionic makes a futex syscall per broadcast even with nobody waiting; the
 * job system does that ~100k times a second.) All under g_wlock. */
typedef struct Waiter {
    pthread_cond_t cv;
    uint32_t n;
    Waitable *const *objs;
    struct Waiter *prev, *next;
} Waiter;
static Waiter *g_waiters;
static __thread Waiter *t_waiter;

static void wake_waiters(Waitable *w, int max_wake) {
    int woke = 0;
    for (Waiter *t = g_waiters; t; t = t->next) {
        for (uint32_t i = 0; i < t->n; i++) {
            if (t->objs[i] == w) {
                pthread_cond_signal(&t->cv);
                if (max_wake > 0 && ++woke >= max_wake) return;
                break;
            }
        }
    }
}

static uint32_t cur_tid(void);

static int w_ready(Waitable *w) {
    switch (w->kind) {
    case H_MUTEX: return w->owner == 0 || w->owner == cur_tid();
    case H_SEM: return w->count > 0;
    default: return w->signaled;
    }
}

static void w_acquire(Waitable *w) {
    switch (w->kind) {
    case H_MUTEX: w->owner = cur_tid(); w->recursion++; break;
    case H_SEM: w->count--; break;
    case H_EVENT: if (!w->manual) w->signaled = 0; break;
    default: break;
    }
}

static uint32_t wait_objects(uint32_t n, const uint32_t *hs, int all, uint32_t ms) {
    Waitable *w[64];
    if (n > 64) n = 64;
    for (uint32_t i = 0; i < n; i++) {
        struct HObj *s = h_slot(hs[i]);
        w[i] = s ? (Waitable *)s->obj : NULL;
        if (!w[i] || (s->type != H_EVENT && s->type != H_MUTEX && s->type != H_SEM && s->type != H_THREAD)) {
            LOG("wait on bad handle %08x", hs[i]);
            return 0xFFFFFFFFu;
        }
    }
    struct timespec dl;
    int dl_init = 0;
    pthread_mutex_lock(&g_wlock);
    for (;;) {
        if (all) {
            uint32_t k;
            for (k = 0; k < n && w_ready(w[k]); k++) {}
            if (k == n) {
                for (k = 0; k < n; k++) w_acquire(w[k]);
                pthread_mutex_unlock(&g_wlock);
                return 0;
            }
        } else {
            for (uint32_t k = 0; k < n; k++)
                if (w_ready(w[k])) {
                    w_acquire(w[k]);
                    pthread_mutex_unlock(&g_wlock);
                    return k;
                }
        }
        if (ms == 0) break;
        if (!t_waiter) {
            t_waiter = calloc(1, sizeof *t_waiter);
            pthread_condattr_t ca;
            pthread_condattr_init(&ca);
            pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
            pthread_cond_init(&t_waiter->cv, &ca);
            pthread_condattr_destroy(&ca);
        }
        if (ms != 0xFFFFFFFFu && !dl_init) {
            clock_gettime(CLOCK_MONOTONIC, &dl);
            dl.tv_sec += ms / 1000;
            dl.tv_nsec += (long)(ms % 1000) * 1000000;
            if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; }
            dl_init = 1;
        }
        Waiter *me = t_waiter;
        me->n = n;
        me->objs = w;
        me->prev = NULL;
        me->next = g_waiters;
        if (g_waiters) g_waiters->prev = me;
        g_waiters = me;
        int timed_out = 0;
        if (ms == 0xFFFFFFFFu) pthread_cond_wait(&me->cv, &g_wlock);
        else timed_out = pthread_cond_timedwait(&me->cv, &g_wlock, &dl) == ETIMEDOUT;
        if (me->prev) me->prev->next = me->next; else g_waiters = me->next;
        if (me->next) me->next->prev = me->prev;
        if (timed_out) {
            /* one last look, as Windows would have caught a signal at the deadline */
            for (uint32_t k = 0; !all && k < n; k++)
                if (w_ready(w[k])) { w_acquire(w[k]); pthread_mutex_unlock(&g_wlock); return k; }
            break;
        }
    }
    pthread_mutex_unlock(&g_wlock);
    return WAIT_TIMEOUT;
}

static Waitable *w_new(int kind) {
    Waitable *w = calloc(1, sizeof *w);
    w->kind = kind;
    return w;
}

static void w_signal(Waitable *w) {
    pthread_mutex_lock(&g_wlock);
    w->signaled = 1;
    wake_waiters(w, (w->kind == H_EVENT && !w->manual) ? 1 : 0);
    pthread_mutex_unlock(&g_wlock);
}

/* ===================== threads / TEB ===================== */
static __thread CPU *t_cpu;
static uint32_t g_next_tid = 0x100;
static int g_stack_used[GUEST_STACK_SLOTS];
static pthread_mutex_t g_tlock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_tls_used[64 + 512];

CPU *rt_new_cpu(void) {
    CPU *c = calloc(1, sizeof(CPU));
    c->fpu_cw = 0x27F;
    c->mxcsr = 0x1F80;
    return c;
}

CPU *rt_current_cpu(void) { return t_cpu; }

#define TEB(c) ((c)->fs_base)
static uint32_t cur_tid(void) { return t_cpu ? M32(TEB(t_cpu) + 0x24) : 1; }

/* Static TLS (__declspec(thread)) of the exe: each thread gets a copy of the
 * template, found through TEB+0x2C[_tls_index]. Set by main.c's PE loader. */
static uint32_t g_tls_start, g_tls_size, g_tls_zero;
void rt_set_static_tls(uint32_t start, uint32_t end, uint32_t index_addr, uint32_t zero_fill) {
    g_tls_start = start;
    g_tls_size = end - start;
    g_tls_zero = zero_fill;
    if (index_addr) M32(index_addr) = 0;
    if (t_cpu && !M32(M32(TEB(t_cpu) + 0x2C))) {  /* the thread that loaded the exe */
        uint32_t blk = gmalloc(g_tls_size + g_tls_zero + 16);
        memcpy(MEM + blk, MEM + g_tls_start, g_tls_size);
        memset(MEM + blk + g_tls_size, 0, g_tls_zero + 16);
        M32(M32(TEB(t_cpu) + 0x2C)) = blk;
    }
}

static __thread uint32_t t_preset_tid;  /* id CreateThread already handed out */

/* big.LITTLE / 1+3+4 (Snapdragon 865) topology-aware affinity:
 * - Main/render thread (slot 0) gets exclusive Prime core (cpu7 @ 2.84 GHz, 512 KB L2).
 * - Guest worker threads & DXVK CS/Submit get Big cores (cpu4-6 @ 2.42 GHz).
 * - Background host threads (audio, shader compilers, watchdog, timers) use Little cores (cpu0-3 @ 1.80 GHz)
 *   so all 8 SoC cores work together instead of cramming 12+ threads onto 4 big cores. */
static pthread_once_t g_cpu_once = PTHREAD_ONCE_INIT;
static int g_guest_cpu = -1;     /* singlecore.txt override, else -1 */
static int g_prime_cpu = -1;     /* lone prime core (e.g. SD865 cpu7), else -1 */
static int g_fast_set, g_has_big, g_has_little;
static cpu_set_t g_fast, g_big, g_little, g_all;
static __thread int t_thread_slot = -1;

static void init_cpu_topology(void) {
#ifdef __ANDROID__
    extern char g_save_dir[];
    char path[1100];
    long khz[16] = {0}, best = -1;
    int ncpu = 0, best_cpu = -1;
    for (int i = 0; i < 16; i++) {
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fscanf(f, "%ld", &khz[i]) == 1 && khz[i] >= best) { best = khz[i]; best_cpu = i; }
        fclose(f);
        ncpu = i + 1;
    }
    snprintf(path, sizeof path, "%s/singlecore.txt", g_save_dir);
    if (access(path, F_OK) == 0) {
        g_guest_cpu = best_cpu >= 0 ? best_cpu : 0;
        LOG("guest threads pinned to cpu %d (%ld kHz)", g_guest_cpu, best);
        return;
    }
    snprintf(path, sizeof path, "%s/allcores.txt", g_save_dir);
    long second = -1;
    int ntop = 0, nfast = 0, nbig = 0, nlit = 0;
    for (int i = 0; i < ncpu; i++) {
        if (khz[i] == best) ntop++;
        else if (khz[i] > second) second = khz[i];
    }
    long cut = ntop >= 2 || second <= 0 ? best : second;
    CPU_ZERO(&g_fast); CPU_ZERO(&g_big); CPU_ZERO(&g_little); CPU_ZERO(&g_all);
    for (int i = 0; i < ncpu; i++) {
        if (khz[i] > 0) CPU_SET(i, &g_all);
        if (khz[i] > 0 && khz[i] >= cut) {
            CPU_SET(i, &g_fast);
            nfast++;
            if (ntop == 1 && khz[i] == best) {
                g_prime_cpu = i;
            } else {
                CPU_SET(i, &g_big);
                nbig++;
            }
        } else if (khz[i] > 0) {
            CPU_SET(i, &g_little);
            nlit++;
        }
    }
    if (access(path, F_OK) == 0 || best <= 0 || nfast < 2 || nfast >= ncpu) {
        g_prime_cpu = -1;
        LOG("cpu affinity: all cores (%d fast of %d)", nfast, ncpu);
    } else {
        g_fast_set = 1;
        g_has_big = (nbig > 0);
        g_has_little = (nlit > 0);
        LOG("cpu affinity: 1+3+4 active (prime=%d @ %ldkHz, big=%d @ %ldkHz, little=%d)",
            g_prime_cpu, best, nbig, second > 0 ? second : best, nlit);
    }
#endif
}

static void pin_guest_slot(int slot) {
#ifdef __ANDROID__
    pthread_once(&g_cpu_once, init_cpu_topology);
    if (g_guest_cpu >= 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(g_guest_cpu, &set);
        sched_setaffinity(0, sizeof set, &set);
    } else if (g_fast_set) {
        if (slot == 0) {
            /* Main/render thread: pin to fast cluster (Big+Prime, e.g. cpu4-7) at high
             * priority (-8). Never pin solely to Prime cpu7 because Qualcomm core_ctl
             * keeps cpu7 isolated at boot and silently resets isolated-only masks to 0-7. */
            sched_setaffinity(0, sizeof g_fast, &g_fast);
            setpriority(PRIO_PROCESS, 0, -8);
        } else if (slot > 0) {
            /* Skyrim background worker/streaming/Havok threads: explicitly clear parent's
             * fast-only mask to all CPUs (0-7). At 30 FPS Qualcomm core_ctl isolates cpu4
             * & cpu7 leaving only 2 active big cores; letting workers spill onto the 4
             * idle Little cores eliminates >90k involuntary preemptions of Main & DXVK CS. */
            sched_setaffinity(0, sizeof g_all, &g_all);
            setpriority(PRIO_PROCESS, 0, 0);
        } else {
            sched_setaffinity(0, sizeof g_fast, &g_fast);
        }
    }
#else
    (void)slot;
#endif
}

static void pin_guest_thread(void) { pin_guest_slot(t_thread_slot); }

/* Render-critical host threads (DXVK CS/Submit/Turnip): pin to fast cluster (cpu4-7)
 * at elevated priority (-4) so command recording/submission is never starved. */
void rt_host_affinity_begin(void) {
#ifdef __ANDROID__
    pthread_once(&g_cpu_once, init_cpu_topology);
    if (g_guest_cpu >= 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        long n = sysconf(_SC_NPROCESSORS_CONF);
        for (int i = 0; i < n && i < CPU_SETSIZE; i++)
            if (i != g_guest_cpu || n == 1) CPU_SET(i, &set);
        sched_setaffinity(0, sizeof set, &set);
    } else if (g_fast_set) {
        sched_setaffinity(0, sizeof g_fast, &g_fast);
        setpriority(PRIO_PROCESS, 0, -4);
    }
#endif
}

void rt_host_affinity_end(void) { pin_guest_thread(); }

/* Background host threads (DXVK shader compilers, watchdog, timers):
 * offload to Little cores (cpu0-3) so they never preempt big/prime cores. */
__attribute__((visibility("default"))) void rt_pin_background_thread(void) {
#ifdef __ANDROID__
    pthread_once(&g_cpu_once, init_cpu_topology);
    if (g_has_little) sched_setaffinity(0, sizeof g_little, &g_little);
#endif
}

/* Real-time audio threads (XAudio2 mixer & SDL audio output):
 * allow Little + Big cores (never Prime cpu7) with elevated audio priority (nice -16)
 * so DXVK shader compilers on Little cores can never starve audio and cause crackles. */
__attribute__((visibility("default"))) void rt_pin_audio_thread(void) {
#ifdef __ANDROID__
    pthread_once(&g_cpu_once, init_cpu_topology);
    if (g_has_little || g_has_big) {
        cpu_set_t set;
        CPU_ZERO(&set);
        for (int i = 0; i < CPU_SETSIZE; i++) {
            if ((g_has_little && CPU_ISSET(i, &g_little)) || (g_has_big && CPU_ISSET(i, &g_big)))
                CPU_SET(i, &set);
        }
        sched_setaffinity(0, sizeof set, &set);
    }
    setpriority(PRIO_PROCESS, 0, -16);
#endif
}

void rt_thread_init(CPU *c) {
    prctl(PR_SET_TIMERSLACK, 1, 0, 0, 0);
    extern void rt_altstack(void);
    rt_altstack();  /* crash reports work on stack overflows too */
    pthread_mutex_lock(&g_tlock);
    int slot = -1;
    for (int i = 0; i < GUEST_STACK_SLOTS; i++)
        if (!g_stack_used[i]) { slot = i; g_stack_used[i] = 1; break; }
    uint32_t tid = t_preset_tid ? t_preset_tid : (g_next_tid += 4);
    pthread_mutex_unlock(&g_tlock);
    if (slot < 0) rt_fatal("too many guest threads");
    t_thread_slot = slot;
    pin_guest_slot(slot);
    LOG("thread slot %d taken (tid %u)", slot, tid);
    uint32_t stack_lo = GUEST_STACK_BASE + slot * GUEST_STACK_SIZE;
    uint32_t stack_hi = stack_lo + GUEST_STACK_SIZE - 64;
    uint32_t teb = GUEST_TEB_BASE + slot * 0x2000;
    memset(MEM + teb, 0, 0x2000);
    M32(teb + 0x00) = 0xFFFFFFFFu;     /* SEH chain end */
    M32(teb + 0x04) = stack_hi;
    M32(teb + 0x08) = stack_lo;
    M32(teb + 0x18) = teb;
    M32(teb + 0x20) = 0x42;            /* process id */
    M32(teb + 0x24) = tid;
    M32(teb + 0x2C) = teb + 0x1000;    /* static TLS pointer array */
    if (g_tls_size + g_tls_zero) {
        uint32_t blk = gmalloc(g_tls_size + g_tls_zero + 16);
        memcpy(MEM + blk, MEM + g_tls_start, g_tls_size);
        memset(MEM + blk + g_tls_size, 0, g_tls_zero + 16);
        M32(teb + 0x1000) = blk;  /* _tls_index is 0 */
    }
    M32(teb + 0x30) = GUEST_MISC_BASE; /* PEB */
    c->fs_base = teb;
    c->r[4] = stack_hi;
    c->thread = (void *)(intptr_t)slot;
    t_cpu = c;
}

static void thread_exit_slot(CPU *c) {
    LOG("thread slot %d released", (int)(intptr_t)c->thread);
    pthread_mutex_lock(&g_tlock);
    g_stack_used[(intptr_t)c->thread] = 0;
    pthread_mutex_unlock(&g_tlock);
}
/* For host-created helper threads (timers) that ran guest code. */
void rt_thread_exit(CPU *c) { thread_exit_slot(c); free(c); }

/* For crash reports: the faulting thread's guest state. */
void rt_dump_guest(void) {
    CPU *c = t_cpu;
    if (!c) { fprintf(stderr, "  (not a guest thread)\n"); return; }
    fprintf(stderr, "  guest slot %d fs %08x tls array %08x [0] %08x tid %u\n", (int)(intptr_t)c->thread, c->fs_base,
            M32(c->fs_base + 0x2C), M32(M32(c->fs_base + 0x2C) & ~3u), M32(c->fs_base + 0x24));
    fprintf(stderr, "  eax %08x ecx %08x edx %08x ebx %08x esp %08x ebp %08x esi %08x edi %08x\n",
            c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5], c->r[6], c->r[7]);
    fprintf(stderr, "  slots used:");
    for (int i = 0; i < GUEST_STACK_SLOTS; i++) if (g_stack_used[i]) fprintf(stderr, " %d", i);
    fputc('\n', stderr);
}

void rt_set_last_error(CPU *c, uint32_t e) { M32(TEB(c) + 0x34) = e; }
uint32_t rt_get_last_error(CPU *c) { return M32(TEB(c) + 0x34); }

typedef struct {
    Waitable w;
    uint32_t start, param, tid, exit_code;
    int suspended;
    pthread_t pt;
} GThread;

static __thread GThread *t_gthread;
static void *thread_main(void *arg) {
    GThread *t = arg;
    t_gthread = t;
    CPU *c = rt_new_cpu();
    t_preset_tid = t->tid;
    rt_thread_init(c);
    pthread_mutex_lock(&g_wlock);
    while (t->suspended) pthread_cond_wait(&g_wcond, &g_wlock);
    pthread_mutex_unlock(&g_wlock);
    uint32_t args[1] = {t->param};
    t->exit_code = rt_invoke(c, t->start, 1, args);
    thread_exit_slot(c);
    w_signal(&t->w);
    return NULL;
}

SHIM(CreateThread) {
    GThread *t = calloc(1, sizeof *t);
    t->w.kind = H_THREAD;
    t->start = ARG(2);
    t->param = ARG(3);
    t->suspended = (ARG(4) & 4) != 0;
    t->exit_code = 0x103; /* STILL_ACTIVE */
    /* the id returned here must be what the thread's GetCurrentThreadId says:
     * Skyrim stores its IO thread's id from here and compares the two */
    pthread_mutex_lock(&g_tlock);
    t->tid = g_next_tid += 4;
    pthread_mutex_unlock(&g_tlock);
    uint32_t h = h_new(H_THREAD, t);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_create(&t->pt, &at, thread_main, t);
    if (ARG(5)) M32(ARG(5)) = t->tid;
    LOG("CreateThread start=%08x param=%08x", t->start, t->param);
    RET(h, 6);
}

SHIM(ResumeThread) {
    GThread *t = h_get(ARG(0), H_THREAD);
    uint32_t prev = 0;
    if (t) {
        pthread_mutex_lock(&g_wlock);
        prev = t->suspended;
        t->suspended = 0;
        pthread_cond_broadcast(&g_wcond);
        pthread_mutex_unlock(&g_wlock);
    }
    RET(prev, 1);
}

SHIM(GetExitCodeThread) {
    GThread *t = h_get(ARG(0), H_THREAD);
    if (ARG(1)) M32(ARG(1)) = t ? t->exit_code : 0;
    RET(t != NULL, 2);
}

SHIM(GetCurrentThreadId) { RET(M32(TEB(c) + 0x24), 0); }
SHIM(GetCurrentProcessId) { RET(0x42, 0); }
SHIM(GetCurrentThread) { RET(0xFFFFFFFEu, 0); }
SHIM(GetCurrentProcess) { RET(0xFFFFFFFFu, 0); }
SHIM(SetThreadPriority) {
    int prio = (int32_t)ARG(1);
    if (ARG(0) == 0xFFFFFFFEu && t_thread_slot != 0) {
        int nice_val = prio <= -2 ? 12 : prio == -1 ? 6 : prio == 0 ? 0 : -4;
        setpriority(PRIO_PROCESS, 0, nice_val);
        if (prio <= -2) rt_pin_background_thread();
    }
    RET(1, 2);
}
SHIM(SetThreadAffinityMask) { RET(1, 2); }
SHIM(SetProcessAffinityMask) { RET(1, 2); }
/* The game sizes its job system from the processor count; it used to see 1.
 * Report the cores, capped at 4 (the phone's big cores, and what a 2011 PC
 * had), since the game's threads now really run in parallel. */
static uint32_t guest_cpus(void) {
    long n = sysconf(_SC_NPROCESSORS_CONF);
    return n < 1 ? 1 : n > 4 ? 4 : (uint32_t)n;
}
SHIM(GetProcessAffinityMask) {
    uint32_t mask = (1u << guest_cpus()) - 1;
    if (ARG(1)) M32(ARG(1)) = mask;
    if (ARG(2)) M32(ARG(2)) = mask;
    RET(1, 3);
}
SHIM(SetThreadExecutionState) { RET(0x80000000u, 1); }
static inline void rt_sleep_ms(uint32_t ms) {
    if (ms == 0) { sched_yield(); return; }
    struct timespec ts;
    uint64_t ns = (ms == 1) ? 700000ull : (uint64_t)ms * 1000000ull;
    ts.tv_sec = (time_t)(ns / 1000000000ull);
    ts.tv_nsec = (long)(ns % 1000000000ull);
    clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, NULL);
}
SHIM(Sleep) {
    rt_sleep_ms(ARG(0));
    RET(0, 1);
}

/* ===================== TLS ===================== */
/* Windows has 64 TEB slots plus 1024 expansion slots, and Skyrim's per-thread
 * pools take one index each: with only 64, TlsAlloc failed while loading a
 * save, every pool shared index -1 and ran out of entries (0.17 crash).
 * Slots 64+ live in the TEB at +0x1800 (512 of them, to the end of the TEB). */
#define TLS_SLOTS (64 + 512)
static uint32_t tls_off(uint32_t i) { return i < 64 ? 0xE10 + 4 * i : 0x1800 + 4 * (i - 64); }

SHIM(TlsAlloc) {
    pthread_mutex_lock(&g_tlock);
    for (uint32_t i = 0; i < TLS_SLOTS; i++)
        if (!g_tls_used[i]) {
            g_tls_used[i] = 1;
            /* a new index reads 0 in every thread, even after TlsFree reuse */
            for (int k = 0; k < GUEST_STACK_SLOTS; k++) M32(GUEST_TEB_BASE + k * 0x2000 + tls_off(i)) = 0;
            pthread_mutex_unlock(&g_tlock);
            if (i == 64) LOG("TlsAlloc: using expansion slots");
            RET(i, 0);
        }
    pthread_mutex_unlock(&g_tlock);
    LOG("TlsAlloc: out of indices");
    RET(0xFFFFFFFFu, 0);
}
SHIM(TlsFree) {
    if (ARG(0) < TLS_SLOTS) g_tls_used[ARG(0)] = 0;
    RET(ARG(0) < TLS_SLOTS, 1);
}
SHIM(TlsGetValue) {
    rt_set_last_error(c, 0);
    RET(ARG(0) < TLS_SLOTS ? M32(TEB(c) + tls_off(ARG(0))) : 0, 1);
}
SHIM(TlsSetValue) {
    if (ARG(0) < TLS_SLOTS) M32(TEB(c) + tls_off(ARG(0))) = ARG(1);
    RET(ARG(0) < TLS_SLOTS, 2);
}

/* ===================== critical sections (direct futex) =====================
 * Guest CRITICAL_SECTION (24 bytes):
 *   +0x00: atomic uint32_t futex state (0=unlocked, 1=locked uncontended, 2=contended)
 *   +0x04: spin count (InitializeCriticalSectionAndSpinCount)
 *   +0x08: RecursionCount (read by MSVC CRT)
 *   +0x0C: OwningThread (guest TID = TEB+0x24, always >= 1)
 * Fast paths are inlined directly into lifted code (tools/lift.py); slow paths
 * below run only under actual contention, eliminating 100% of cs_get & thunk overhead. */
__attribute__((cold)) void rt_cs_enter_slow(CPU *c, uint32_t cs) {
    uint32_t tid = M32(c->fs_base + 0x24u);
    uint32_t *st = (uint32_t *)(MEM + cs);
    uint32_t spin = M32(cs + 4u) & 0x00FFFFFFu;
    if (spin == 0) spin = 32;
    else if (spin > 128) spin = 128;
    for (uint32_t i = 0; i < spin; i++) {
        if (__atomic_load_n(st, __ATOMIC_RELAXED) == 0u) {
            uint32_t exp = 0u;
            if (__atomic_compare_exchange_n(st, &exp, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                M32(cs + 8u) = 1u;
                __atomic_store_n((uint32_t *)(MEM + cs + 0xCu), tid, __ATOMIC_RELAXED);
                return;
            }
        }
#if defined(__aarch64__)
        __asm__ volatile("yield");
#endif
    }
    while (__atomic_exchange_n(st, 2u, __ATOMIC_ACQUIRE) != 0u) {
#ifdef __linux__
        syscall(SYS_futex, st, FUTEX_WAIT_PRIVATE, 2u, NULL, NULL, 0);
#else
        sched_yield();
#endif
    }
    M32(cs + 8u) = 1u;
    __atomic_store_n((uint32_t *)(MEM + cs + 0xCu), tid, __ATOMIC_RELAXED);
}

__attribute__((cold)) void rt_cs_leave_slow(uint32_t cs) {
#ifdef __linux__
    syscall(SYS_futex, (uint32_t *)(MEM + cs), FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
#else
    (void)cs;
#endif
}

SHIM(InitializeCriticalSection) {
    memset(MEM + ARG(0), 0, 24);
    RET(0, 1);
}
SHIM(DeleteCriticalSection) {
    memset(MEM + ARG(0), 0, 24);
    RET(0, 1);
}
SHIM(EnterCriticalSection) {
    uint32_t cs = ARG(0);
    uint32_t tid = M32(TEB(c) + 0x24);
    if (__atomic_load_n((uint32_t *)(MEM + cs + 0xCu), __ATOMIC_RELAXED) == tid) {
        M32(cs + 8)++;
    } else {
        uint32_t exp = 0u;
        if (__atomic_compare_exchange_n((uint32_t *)(MEM + cs), &exp, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            M32(cs + 8) = 1u;
            __atomic_store_n((uint32_t *)(MEM + cs + 0xCu), tid, __ATOMIC_RELAXED);
        } else {
            rt_cs_enter_slow(c, cs);
        }
    }
    RET(0, 1);
}
SHIM(LeaveCriticalSection) {
    uint32_t cs = ARG(0);
    uint32_t r = M32(cs + 8) - 1u;
    M32(cs + 8) = r;
    if (r == 0u) {
        __atomic_store_n((uint32_t *)(MEM + cs + 0xCu), 0u, __ATOMIC_RELAXED);
        if (__atomic_exchange_n((uint32_t *)(MEM + cs), 0u, __ATOMIC_RELEASE) != 1u)
            rt_cs_leave_slow(cs);
    }
    RET(0, 1);
}

/* ===================== events / mutexes / semaphores ===================== */
SHIM(CreateEventA) {
    Waitable *w = w_new(H_EVENT);
    w->manual = ARG(1) != 0;
    w->signaled = ARG(2) != 0;
    RET(h_new(H_EVENT, w), 4);
}
SHIM(SetEvent) {
    Waitable *w = h_get(ARG(0), H_EVENT);
    if (w) w_signal(w);
    RET(w != NULL, 1);
}
SHIM(ResetEvent) {
    Waitable *w = h_get(ARG(0), H_EVENT);
    if (w) { pthread_mutex_lock(&g_wlock); w->signaled = 0; pthread_mutex_unlock(&g_wlock); }
    RET(w != NULL, 1);
}
SHIM(CreateMutexA) {
    Waitable *w = w_new(H_MUTEX);
    if (ARG(1)) { w->owner = cur_tid(); w->recursion = 1; }
    RET(h_new(H_MUTEX, w), 3);
}
SHIM(ReleaseMutex) {
    Waitable *w = h_get(ARG(0), H_MUTEX);
    if (!w) RET(0, 1);
    pthread_mutex_lock(&g_wlock);
    if (w->owner == cur_tid() && --w->recursion == 0) {
        w->owner = 0;
        wake_waiters(w, 1);
    }
    pthread_mutex_unlock(&g_wlock);
    RET(1, 1);
}
SHIM(CreateSemaphoreA) {
    Waitable *w = w_new(H_SEM);
    w->count = (int)ARG(1);
    w->max = (int)ARG(2);
    RET(h_new(H_SEM, w), 4);
}
SHIM(ReleaseSemaphore) {
    Waitable *w = h_get(ARG(0), H_SEM);
    if (!w) RET(0, 3);
    pthread_mutex_lock(&g_wlock);
    if (ARG(2)) M32(ARG(2)) = (uint32_t)w->count;
    int rel = (int)ARG(1);
    w->count += rel;
    if (w->count > w->max) w->count = w->max;
    wake_waiters(w, rel > 0 ? rel : 1);
    pthread_mutex_unlock(&g_wlock);
    RET(1, 3);
}
SHIM(WaitForSingleObject) {
    uint32_t h = ARG(0);
    RET(wait_objects(1, &h, 0, ARG(1)), 2);
}
SHIM(WaitForMultipleObjects) {
    uint32_t n = ARG(0);
    RET(wait_objects(n, (const uint32_t *)(MEM + ARG(1)), ARG(2), ARG(3)), 4);
}
SHIM(WaitForMultipleObjectsEx) {
    uint32_t n = ARG(0);
    RET(wait_objects(n, (const uint32_t *)(MEM + ARG(1)), ARG(2), ARG(3)), 5);
}

/* ===================== files ===================== */
char g_last_cache_miss[64]; /* newest missing CachedShaders file: the shader about to be compiled */
/* shared: fd belongs to the immutable archive cache (.bsa/.esm), and pos is this
 * handle's own file position. On 64-bit hosts, mmap_base serves ReadFile/ReadFileEx
 * via pure memcpy with ZERO syscalls / ZERO Android FUSE transitions. */
typedef struct {
    int fd;
    char path[1024];
    int shared;
    off_t pos;
    off_t cached_size;
    const uint8_t *mmap_base;
} GFile;

#define MAX_BSA_CACHE 256
static struct { char path[1024]; int fd; off_t size; const uint8_t *mmap_base; } g_bsa_fd[MAX_BSA_CACHE];
static int g_nbsa;
static pthread_mutex_t g_bsa_lock = PTHREAD_MUTEX_INITIALIZER;
static int bsa_open(const char *host, int *first, off_t *size_out, const uint8_t **mmap_out) {
    *first = 0;
    if (size_out) *size_out = -1;
    if (mmap_out) *mmap_out = NULL;
    pthread_mutex_lock(&g_bsa_lock);
    for (int i = 0; i < g_nbsa; i++)
        if (!strcmp(g_bsa_fd[i].path, host)) {
            int fd = g_bsa_fd[i].fd;
            if (size_out) *size_out = g_bsa_fd[i].size;
            if (mmap_out) *mmap_out = g_bsa_fd[i].mmap_base;
            pthread_mutex_unlock(&g_bsa_lock);
            return fd;
        }
    int fd = open(host, O_RDONLY);
    if (fd >= 0 && g_nbsa < MAX_BSA_CACHE) {
        struct stat st;
        off_t sz = (fstat(fd, &st) == 0) ? st.st_size : -1;
        const uint8_t *mm = NULL;
#if defined(__LP64__)
        if (sz > 0) {
            void *p = mmap(NULL, (size_t)sz, PROT_READ, MAP_PRIVATE, fd, 0);
            if (p != MAP_FAILED) mm = (const uint8_t *)p;
        }
#endif
        snprintf(g_bsa_fd[g_nbsa].path, sizeof g_bsa_fd[g_nbsa].path, "%s", host);
        g_bsa_fd[g_nbsa].fd = fd;
        g_bsa_fd[g_nbsa].size = sz;
        g_bsa_fd[g_nbsa].mmap_base = mm;
        g_nbsa++;
        if (size_out) *size_out = sz;
        if (mmap_out) *mmap_out = mm;
        *first = 1;
        const char *bn = strrchr(host, '/');
        LOG("archive: %s (%.1f MiB) %s", bn ? bn + 1 : host,
            sz > 0 ? (double)sz / (1024.0 * 1024.0) : 0.0,
            mm ? "mmap zero-syscall" : "pread fallback");
    } else if (fd >= 0) *first = -1;  /* cache full: an ordinary handle */
    pthread_mutex_unlock(&g_bsa_lock);
    return fd;
}
typedef struct {
    DIR *dirs[130];
    int ndirs, cur;
    char pat[260];
    char **seen;
    int nseen, capseen;
} GFind;

static const char *k_win_game_prefix = GAME_WIN_PREFIX;
static const char *k_win_user_prefix = "\\users\\player\\";

/* Virtual mod overlay (port/mods/mods.txt) + in-memory case-folded VFS hash index:
 * eliminates 95-99% of Android FUSE stat()/opendir() syscalls on 68k+ loose mod files.
 * NOTE: named g_nvfs_mods (NOT g_nmods) to avoid colliding with PE module count g_nmods! */
#define MAX_MOD_DIRS 128
static char g_mod_dirs[MAX_MOD_DIRS][1024];
static size_t g_mod_dir_len[MAX_MOD_DIRS];
static int g_nvfs_mods;

/* Open-addressed FNV-1a hash tables for lazy per-directory VFS RAM indexing:
 * - g_vfs_ht:      lowercase Data-relative path -> winning host path (mod overrides vanilla Data/)
 * - g_vfs_dir_ht:  "<root_idx>:<rel_dir>" -> exact host dir path for roots containing that subdir
 * - g_vfs_loaded:  lowercase rel_dir set -> directories whose direct children are already cached
 * Startup scans ONLY top-level Data/ + mod roots (<5 ms instead of 25 s on 68k loose .fuz files);
 * subdirectories are read once on first access via readdir() and cached in RAM forever. */
typedef struct { uint64_t hash; uint32_t key_off; uint32_t val_off; } VfsEnt;
typedef struct { VfsEnt *tab; size_t cap, len; } VfsMap;
static VfsMap g_vfs_ht, g_vfs_dir_ht, g_vfs_loaded;
static int g_nvfs_roots;
static char *g_vfs_pool;
static size_t g_vfs_pool_len, g_vfs_pool_cap;
static int g_vfs_ready;
static pthread_rwlock_t g_vfs_rwlock = PTHREAD_RWLOCK_INITIALIZER;

static uint64_t vfs_hash_ci(const char *s, char *norm_out, size_t norm_sz, size_t *out_len) {
    uint64_t h = 14695981039346656037ull;
    uint64_t h_trimmed = h;
    size_t n = 0, n_trimmed = 0;
    unsigned char prev = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (c == '\\') c = '/';
        else if ((unsigned)(c - 'A') <= 25u) c = (unsigned char)(c + 32);
        if (c == '/' && n > 0 && prev == '/') continue;
        prev = c;
        if (norm_out) {
            if (n + 1 >= norm_sz) break;
            norm_out[n] = (char)c;
        }
        n++;
        h ^= c;
        h *= 1099511628211ull;
        if (c != '/') {
            n_trimmed = n;
            h_trimmed = h;
        }
    }
    if (norm_out) {
        n = n_trimmed;
        h = h_trimmed;
        norm_out[n] = 0;
    }
    if (out_len) *out_len = n;
    return h ? h : 1;
}

static uint64_t vfs_hash_raw(const char *s, size_t n) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; i++) { h ^= (unsigned char)s[i]; h *= 1099511628211ull; }
    return h ? h : 1;
}

static uint32_t vfs_pool_add(const char *s, size_t len) {
    if (g_vfs_pool_len + len + 1 > g_vfs_pool_cap) {
        size_t ncap = g_vfs_pool_cap ? g_vfs_pool_cap * 2 : (1u << 20);
        while (ncap < g_vfs_pool_len + len + 1) ncap *= 2;
        char *np = realloc(g_vfs_pool, ncap);
        if (!np) return 0;
        g_vfs_pool = np;
        g_vfs_pool_cap = ncap;
    }
    uint32_t off = (uint32_t)g_vfs_pool_len;
    memcpy(g_vfs_pool + off, s, len + 1);
    g_vfs_pool_len += len + 1;
    return off;
}

static void vfs_map_grow(VfsMap *m, size_t new_cap) {
    VfsEnt *nt = calloc(new_cap, sizeof(VfsEnt));
    if (!nt) return;
    size_t mask = new_cap - 1;
    for (size_t i = 0; i < m->cap; i++) {
        if (!m->tab[i].hash || m->tab[i].val_off == 0) continue;
        size_t idx = (size_t)m->tab[i].hash & mask;
        while (nt[idx].hash) idx = (idx + 1) & mask;
        nt[idx] = m->tab[i];
    }
    free(m->tab);
    m->tab = nt;
    m->cap = new_cap;
}

static void vfs_map_put_locked(VfsMap *m, const char *key, uint64_t h, size_t klen, const char *val, int overwrite) {
    if (!m->cap || (m->len + 1) * 10 >= m->cap * 7)
        vfs_map_grow(m, m->cap ? m->cap * 2 : 1024);
    if (!m->tab) return;
    size_t mask = m->cap - 1;
    size_t idx = (size_t)h & mask;
    while (m->tab[idx].hash) {
        if (m->tab[idx].hash == h && !strcmp(g_vfs_pool + m->tab[idx].key_off, key)) {
            if (overwrite || m->tab[idx].val_off == 0) {
                uint32_t vo = val ? vfs_pool_add(val, strlen(val)) : 1u;
                if (vo) m->tab[idx].val_off = vo;
            }
            return;
        }
        idx = (idx + 1) & mask;
    }
    uint32_t ko = vfs_pool_add(key, klen);
    uint32_t vo = val ? vfs_pool_add(val, strlen(val)) : 1u;
    if (!ko || !vo) return;
    m->tab[idx].hash = h;
    m->tab[idx].key_off = ko;
    m->tab[idx].val_off = vo;
    m->len++;
}

static uint32_t vfs_map_get_locked(const VfsMap *m, const char *key, uint64_t h) {
    if (!m->tab || !m->cap) return 0;
    size_t mask = m->cap - 1;
    size_t idx = (size_t)h & mask;
    while (m->tab[idx].hash) {
        if (m->tab[idx].hash == h && !strcmp(g_vfs_pool + m->tab[idx].key_off, key))
            return m->tab[idx].val_off;
        idx = (idx + 1) & mask;
    }
    return 0;
}

static void vfs_ensure_dir_locked(const char *rel_dir) {
    size_t rlen = strlen(rel_dir);
    uint64_t rh = vfs_hash_raw(rel_dir, rlen);
    if (vfs_map_get_locked(&g_vfs_loaded, rel_dir, rh)) return;
    if (rlen > 0) {
        const char *sl = strrchr(rel_dir, '/');
        if (sl) {
            char parent[1024];
            size_t plen = (size_t)(sl - rel_dir);
            if (plen >= sizeof parent) plen = sizeof parent - 1;
            memcpy(parent, rel_dir, plen);
            parent[plen] = 0;
            vfs_ensure_dir_locked(parent);
        } else {
            vfs_ensure_dir_locked("");
        }
    }
    char dkey[1088], child_host[1024], child_rel[1024], norm[1024];
    for (int r = 0; r < g_nvfs_roots; r++) {
        size_t dklen = (size_t)snprintf(dkey, sizeof dkey, "%d:%s", r, rel_dir);
        uint32_t ho = vfs_map_get_locked(&g_vfs_dir_ht, dkey, vfs_hash_raw(dkey, dklen));
        if (!ho) continue;
        /* Copy host_dir onto stack before pool reallocs can move g_vfs_pool! */
        char host_dir[1024];
        snprintf(host_dir, sizeof host_dir, "%s", g_vfs_pool + ho);
        DIR *d = opendir(host_dir);
        if (!d) continue;
        int dfd = dirfd(d);
        struct dirent *de;
        while ((de = readdir(d))) {
            const char *name = de->d_name;
            if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) continue;
            if (!strcmp(name, ".nomedia") || !strcmp(name, ".modmeta")) continue;
            snprintf(child_host, sizeof child_host, "%s/%s", host_dir, name);
            if (rlen) snprintf(child_rel, sizeof child_rel, "%s/%s", rel_dir, name);
            else snprintf(child_rel, sizeof child_rel, "%s", name);
            size_t nlen = 0;
            uint64_t h = vfs_hash_ci(child_rel, norm, sizeof norm, &nlen);
            vfs_map_put_locked(&g_vfs_ht, norm, h, nlen, child_host, 1);
            int is_dir = 0;
            if (de->d_type == DT_DIR) is_dir = 1;
            else if (de->d_type == DT_UNKNOWN) {
                struct stat st;
                if (fstatat(dfd, name, &st, 0) == 0 && S_ISDIR(st.st_mode)) is_dir = 1;
            }
            if (is_dir) {
                size_t cklen = (size_t)snprintf(dkey, sizeof dkey, "%d:%s", r, norm);
                vfs_map_put_locked(&g_vfs_dir_ht, dkey, vfs_hash_raw(dkey, cklen), cklen, child_host, 1);
            }
        }
        closedir(d);
    }
    vfs_map_put_locked(&g_vfs_loaded, rel_dir, rh, rlen, NULL, 1);
}

/* ---------------- Persistent binary VFS index cache (port/vfs_cache.bin) ---------------- */
#define VFS_CACHE_MAGIC 0x56465332u  /* "VFS2" */
typedef struct {
    uint32_t magic;
    uint32_t reserved;
    uint64_t fingerprint;
    uint32_t pool_len;
    uint32_t n_ht;
    uint32_t n_dir;
    uint32_t n_loaded;
} VfsCacheHdr;
typedef struct { uint32_t ko, vo; } VfsDiskPair;

static uint64_t g_vfs_fp;
static uint32_t g_vfs_new_dirs;
static int g_vfs_atexit_set;

static void fnv_mix(uint64_t *h, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    uint64_t v = *h;
    for (size_t i = 0; i < n; i++) { v ^= p[i]; v *= 1099511628211ull; }
    *h = v;
}

static uint64_t vfs_compute_fingerprint(const char *data_dir, const char *listp) {
    (void)listp;
    /* Hash ordered active mod list + Data/ and mod root mtimes (NOT mods.txt mtime,
     * because LauncherActivity re-saves identical mods.txt on every launch). */
    uint64_t h = 14695981039346656037ull;
    struct stat st;
    fnv_mix(&h, data_dir, strlen(data_dir) + 1);
    if (stat(data_dir, &st) == 0) {
        int64_t m[2] = {(int64_t)st.st_mtim.tv_sec, (int64_t)st.st_mtim.tv_nsec};
        fnv_mix(&h, m, sizeof m);
    }
    fnv_mix(&h, &g_nvfs_mods, sizeof g_nvfs_mods);
    for (int i = 0; i < g_nvfs_mods; i++) {
        fnv_mix(&h, g_mod_dirs[i], g_mod_dir_len[i] + 1);
        if (stat(g_mod_dirs[i], &st) == 0) {
            int64_t m[2] = {(int64_t)st.st_mtim.tv_sec, (int64_t)st.st_mtim.tv_nsec};
            fnv_mix(&h, m, sizeof m);
        }
    }
    return h ? h : 1ull;
}

static void vfs_cache_save_locked(void) {
    if (!g_vfs_ready || !g_vfs_fp || g_vfs_pool_len < 2) return;
    char path[1100], tmp[1116];
    snprintf(path, sizeof path, "%s/port/vfs_cache.bin", g_game_dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return;
    VfsCacheHdr hdr;
    hdr.magic = VFS_CACHE_MAGIC;
    hdr.reserved = 0;
    hdr.fingerprint = g_vfs_fp;
    hdr.pool_len = (uint32_t)g_vfs_pool_len;
    hdr.n_ht = (uint32_t)g_vfs_ht.len;
    hdr.n_dir = (uint32_t)g_vfs_dir_ht.len;
    hdr.n_loaded = (uint32_t)g_vfs_loaded.len;
    int ok = fwrite(&hdr, sizeof hdr, 1, fp) == 1 &&
             fwrite(g_vfs_pool, 1, g_vfs_pool_len, fp) == g_vfs_pool_len;
    const VfsMap *maps[3] = {&g_vfs_ht, &g_vfs_dir_ht, &g_vfs_loaded};
    for (int m = 0; m < 3 && ok; m++) {
        for (size_t i = 0; i < maps[m]->cap; i++) {
            if (!maps[m]->tab[i].hash) continue;
            VfsDiskPair pr = {maps[m]->tab[i].key_off, maps[m]->tab[i].val_off};
            if (fwrite(&pr, sizeof pr, 1, fp) != 1) { ok = 0; break; }
        }
    }
    fclose(fp);
    if (ok) rename(tmp, path);
    else unlink(tmp);
}

static void vfs_cache_atexit(void) {
    if (!g_vfs_ready || !g_vfs_new_dirs) return;
    pthread_rwlock_wrlock(&g_vfs_rwlock);
    vfs_cache_save_locked();
    g_vfs_new_dirs = 0;
    pthread_rwlock_unlock(&g_vfs_rwlock);
}

static int vfs_cache_load(uint64_t fp_want) {
    char path[1100];
    snprintf(path, sizeof path, "%s/port/vfs_cache.bin", g_game_dir);
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    VfsCacheHdr hdr;
    if (fread(&hdr, sizeof hdr, 1, fp) != 1 || hdr.magic != VFS_CACHE_MAGIC ||
        hdr.fingerprint != fp_want || hdr.pool_len < 2 || hdr.pool_len > (64u << 20) ||
        hdr.n_ht > 500000u || hdr.n_dir > 200000u || hdr.n_loaded > 200000u) {
        fclose(fp);
        return 0;
    }
    char *pool = malloc(hdr.pool_len);
    if (!pool) { fclose(fp); return 0; }
    if (fread(pool, 1, hdr.pool_len, fp) != hdr.pool_len || pool[hdr.pool_len - 1] != 0) {
        free(pool); fclose(fp); return 0;
    }
    size_t total_pairs = (size_t)hdr.n_ht + hdr.n_dir + hdr.n_loaded;
    VfsDiskPair *pairs = total_pairs ? malloc(total_pairs * sizeof(VfsDiskPair)) : NULL;
    if (total_pairs && (!pairs || fread(pairs, sizeof(VfsDiskPair), total_pairs, fp) != total_pairs)) {
        free(pairs); free(pool); fclose(fp); return 0;
    }
    fclose(fp);

    free(g_vfs_pool);
    g_vfs_pool = pool;
    g_vfs_pool_len = hdr.pool_len;
    g_vfs_pool_cap = hdr.pool_len;
    VfsMap *maps[3] = {&g_vfs_ht, &g_vfs_dir_ht, &g_vfs_loaded};
    uint32_t counts[3] = {hdr.n_ht, hdr.n_dir, hdr.n_loaded};
    size_t off = 0;
    for (int m = 0; m < 3; m++) {
        size_t cap = 1024;
        while (cap < (size_t)counts[m] * 2) cap *= 2;
        vfs_map_grow(maps[m], cap);
        size_t mask = maps[m]->cap - 1;
        for (uint32_t i = 0; i < counts[m]; i++) {
            uint32_t ko = pairs[off + i].ko, vo = pairs[off + i].vo;
            if (ko >= hdr.pool_len || vo >= hdr.pool_len) continue;
            const char *k = g_vfs_pool + ko;
            uint64_t h = vfs_hash_raw(k, strlen(k));
            size_t idx = (size_t)h & mask;
            while (maps[m]->tab[idx].hash) idx = (idx + 1) & mask;
            maps[m]->tab[idx].hash = h;
            maps[m]->tab[idx].key_off = ko;
            maps[m]->tab[idx].val_off = vo;
            maps[m]->len++;
        }
        off += counts[m];
    }
    free(pairs);
    return 1;
}

static void vfs_index_put(const char *drel, const char *host) {
    if (!g_vfs_ready || !drel || !*drel) return;
    char norm[1024];
    size_t nlen = 0;
    uint64_t h = vfs_hash_ci(drel, norm, sizeof norm, &nlen);
    if (!nlen) return;
    pthread_rwlock_wrlock(&g_vfs_rwlock);
    vfs_map_put_locked(&g_vfs_ht, norm, h, nlen, host, 1);
    pthread_rwlock_unlock(&g_vfs_rwlock);
}

static void vfs_index_remove(const char *drel) {
    if (!g_vfs_ready || !drel || !*drel) return;
    char norm[1024];
    size_t nlen = 0;
    uint64_t h = vfs_hash_ci(drel, norm, sizeof norm, &nlen);
    if (!nlen) return;
    pthread_rwlock_wrlock(&g_vfs_rwlock);
    if (g_vfs_ht.tab && g_vfs_ht.cap) {
        size_t mask = g_vfs_ht.cap - 1;
        size_t idx = (size_t)h & mask;
        while (g_vfs_ht.tab[idx].hash) {
            if (g_vfs_ht.tab[idx].hash == h && !strcmp(g_vfs_pool + g_vfs_ht.tab[idx].key_off, norm)) {
                g_vfs_ht.tab[idx].val_off = 0;
                break;
            }
            idx = (idx + 1) & mask;
        }
    }
    pthread_rwlock_unlock(&g_vfs_rwlock);
}

static int vfs_index_find(const char *drel, char *out, size_t outsz) {
    char norm[1024], parent[1024];
    size_t nlen = 0;
    uint64_t h = vfs_hash_ci(drel, norm, sizeof norm, &nlen);
    if (!nlen) return 0;
    const char *sl = strrchr(norm, '/');
    size_t plen = sl ? (size_t)(sl - norm) : 0;
    memcpy(parent, norm, plen);
    parent[plen] = 0;
    uint64_t ph = vfs_hash_raw(parent, plen);

    pthread_rwlock_rdlock(&g_vfs_rwlock);
    uint32_t vo = vfs_map_get_locked(&g_vfs_ht, norm, h);
    if (vo) {
        snprintf(out, outsz, "%s", g_vfs_pool + vo);
        pthread_rwlock_unlock(&g_vfs_rwlock);
        return 1;
    }
    int dir_loaded = vfs_map_get_locked(&g_vfs_loaded, parent, ph) != 0;
    pthread_rwlock_unlock(&g_vfs_rwlock);
    if (dir_loaded) return 0;

    pthread_rwlock_wrlock(&g_vfs_rwlock);
    size_t prev_loaded = g_vfs_loaded.len;
    vfs_ensure_dir_locked(parent);
    if (g_vfs_loaded.len > prev_loaded) {
        g_vfs_new_dirs += (uint32_t)(g_vfs_loaded.len - prev_loaded);
        if (g_vfs_new_dirs >= 16) {
            vfs_cache_save_locked();
            g_vfs_new_dirs = 0;
        }
    }
    vo = vfs_map_get_locked(&g_vfs_ht, norm, h);
    int hit = 0;
    if (vo) {
        snprintf(out, outsz, "%s", g_vfs_pool + vo);
        hit = 1;
    }
    pthread_rwlock_unlock(&g_vfs_rwlock);
    return hit;
}

void rt_init_mods(void) {
    g_nvfs_mods = 0;
    char listp[1100];
    snprintf(listp, sizeof listp, "%s/port/mods/mods.txt", g_game_dir);
    FILE *f = fopen(listp, "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof line, f) && g_nvfs_mods < MAX_MOD_DIRS) {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\r' || line[l - 1] == '\n' || line[l - 1] == ' ' || line[l - 1] == '\t'))
                line[--l] = 0;
            if (l < 2 || line[0] != '+') continue;
            const char *name = line + 1;
            if (strstr(name, "..") || strchr(name, '/') || strchr(name, '\\')) continue;
            char dir[1024];
            snprintf(dir, sizeof dir, "%s/port/mods/%s", g_game_dir, name);
            struct stat st;
            if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) {
                snprintf(g_mod_dirs[g_nvfs_mods], sizeof g_mod_dirs[0], "%s", dir);
                g_mod_dir_len[g_nvfs_mods] = strlen(dir);
                g_nvfs_mods++;
            }
        }
        fclose(f);
    }
    /* Reserve pool bytes 0..1 as sentinels (0 = empty/deleted, 1 = boolean set member) */
    g_vfs_pool_len = 0;
    vfs_pool_add("", 0);
    vfs_pool_add("", 0);
    char data_dir[1024];
    snprintf(data_dir, sizeof data_dir, "%s/Data", g_game_dir);
    struct stat dst;
    if (stat(data_dir, &dst) != 0) {
        DIR *gd = opendir(g_game_dir);
        if (gd) {
            struct dirent *de;
            while ((de = readdir(gd))) {
                if (!strcasecmp(de->d_name, "Data")) {
                    snprintf(data_dir, sizeof data_dir, "%s/%s", g_game_dir, de->d_name);
                    break;
                }
            }
            closedir(gd);
        }
    }
    /* Seed root 0 (vanilla Data/) and roots 1..N (active mods); load persistent VFS cache if valid. */
    g_nvfs_roots = 1 + g_nvfs_mods;
    g_vfs_fp = vfs_compute_fingerprint(data_dir, listp);
    if (!g_vfs_atexit_set) { g_vfs_atexit_set = 1; atexit(vfs_cache_atexit); }
    if (vfs_cache_load(g_vfs_fp)) {
        g_vfs_ready = 1;
        LOG("vfs: %d active mod(s), loaded persistent cache (%zu files, %zu dirs, 0 FUSE scans)",
            g_nvfs_mods, g_vfs_ht.len, g_vfs_loaded.len);
        return;
    }
    char dkey[32];
    size_t dklen = (size_t)snprintf(dkey, sizeof dkey, "0:");
    vfs_map_put_locked(&g_vfs_dir_ht, dkey, vfs_hash_raw(dkey, dklen), dklen, data_dir, 1);
    for (int i = 0; i < g_nvfs_mods; i++) {
        dklen = (size_t)snprintf(dkey, sizeof dkey, "%d:", i + 1);
        vfs_map_put_locked(&g_vfs_dir_ht, dkey, vfs_hash_raw(dkey, dklen), dklen, g_mod_dirs[i], 1);
    }
    vfs_ensure_dir_locked("");
    g_vfs_ready = 1;
    g_vfs_new_dirs = 1;
    vfs_cache_save_locked();
    LOG("vfs: %d active mod(s), lazy per-dir RAM cache ready (%zu top-level entries)",
        g_nvfs_mods, g_vfs_ht.len);
}

/* Directory listings for case-insensitive lookups. Android's shared storage
   is slow per syscall, and the game probes thousands of missing files (the
   CachedShaders cache), each of which used to re-read the whole directory.
   Entries are dropped when the directory's mtime changes or we create in it. */
typedef struct { char dir[1024]; time_t mtime; long mtime_ns; char *names; size_t len; } DirCache;
#define DIRCACHE_N 64
static DirCache g_dircache[DIRCACHE_N];
static int g_dircache_next;
static pthread_mutex_t g_dircache_mu = PTHREAD_MUTEX_INITIALIZER;

/* Negative cache of confirmed-missing directory prefixes (e.g. <game>/DATA/DATA):
 * Skyrim probes every loose mod file under DATA/DATA/... before DATA/..., which
 * with 68k+ dubbing .fuz files would otherwise trigger >1M FUSE stat() calls. */
#define NEGDIR_N 64
static char g_negdir[NEGDIR_N][512];
static size_t g_negdir_len[NEGDIR_N];
static int g_negdir_next;

static void negdir_clear(void) {
    pthread_mutex_lock(&g_dircache_mu);
    for (int i = 0; i < NEGDIR_N; i++) g_negdir_len[i] = 0;
    pthread_mutex_unlock(&g_dircache_mu);
}

static void negdir_add(const char *path) {
    size_t l = strlen(path);
    if (!l || l + 2 >= sizeof g_negdir[0]) return;
    pthread_mutex_lock(&g_dircache_mu);
    for (int i = 0; i < NEGDIR_N; i++) {
        if (g_negdir_len[i] == l && !strncasecmp(g_negdir[i], path, l)) {
            pthread_mutex_unlock(&g_dircache_mu);
            return;
        }
    }
    int slot = g_negdir_next++ & (NEGDIR_N - 1);
    memcpy(g_negdir[slot], path, l + 1);
    g_negdir_len[slot] = l;
    pthread_mutex_unlock(&g_dircache_mu);
}

static int negdir_hit(const char *path) {
    pthread_mutex_lock(&g_dircache_mu);
    for (int i = 0; i < NEGDIR_N; i++) {
        size_t l = g_negdir_len[i];
        if (l && !strncasecmp(path, g_negdir[i], l) && (path[l] == '/' || path[l] == 0)) {
            pthread_mutex_unlock(&g_dircache_mu);
            return 1;
        }
    }
    pthread_mutex_unlock(&g_dircache_mu);
    return 0;
}

static void dircache_forget(const char *dir) {
    pthread_mutex_lock(&g_dircache_mu);
    for (int i = 0; i < DIRCACHE_N; i++)
        if (g_dircache[i].names && !strcmp(g_dircache[i].dir, dir)) g_dircache[i].dir[0] = 0;
    for (int i = 0; i < NEGDIR_N; i++) g_negdir_len[i] = 0;
    pthread_mutex_unlock(&g_dircache_mu);
}

/* Finds `comp` in directory `dir` ignoring case; copies the real name into comp. */
static int dir_lookup_ci(const char *dir, char *comp, size_t compsz) {
    struct stat st;
    if (stat(dir, &st) != 0) return 0;
    pthread_mutex_lock(&g_dircache_mu);
    DirCache *dc = NULL;
    for (int i = 0; i < DIRCACHE_N; i++)
        if (g_dircache[i].names && !strcmp(g_dircache[i].dir, dir) &&
            g_dircache[i].mtime == st.st_mtim.tv_sec && g_dircache[i].mtime_ns == st.st_mtim.tv_nsec)
            dc = &g_dircache[i];
    if (!dc) {
        DIR *d = opendir(dir);
        if (!d) { pthread_mutex_unlock(&g_dircache_mu); return 0; }
        dc = &g_dircache[g_dircache_next++ & (DIRCACHE_N - 1)];
        free(dc->names);
        dc->names = NULL; dc->len = 0;
        size_t cap = 0;
        struct dirent *de;
        while ((de = readdir(d))) {
            size_t l = strlen(de->d_name) + 1;
            if (dc->len + l > cap) { cap = (cap + l) * 2; dc->names = realloc(dc->names, cap); }
            memcpy(dc->names + dc->len, de->d_name, l);
            dc->len += l;
        }
        closedir(d);
        if (!dc->names) dc->names = calloc(1, 1);
        snprintf(dc->dir, sizeof dc->dir, "%s", dir);
        dc->mtime = st.st_mtim.tv_sec; dc->mtime_ns = st.st_mtim.tv_nsec;
    }
    int hit = 0;
    for (size_t o = 0; o < dc->len; o += strlen(dc->names + o) + 1)
        if (!strcasecmp(dc->names + o, comp)) {
            snprintf(comp, compsz, "%s", dc->names + o);
            hit = 1;
            break;
        }
    pthread_mutex_unlock(&g_dircache_mu);
    return hit;
}

/* Resolve each path component case-insensitively, skipping already-known host root prefix. */
static int resolve_ci_from(char *path, size_t prefix_len) {
    if (negdir_hit(path)) return 0;
    struct stat st;
    if (stat(path, &st) == 0) return 1;
    /* Common miss: the directory exists with the right case, the file doesn't. */
    char *slash = strrchr(path, '/');
    if (slash && slash != path && (size_t)(slash - path) >= prefix_len) {
        *slash = 0;
        int parent_ok = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
        char comp[260];
        int hit = 0;
        if (parent_ok && strlen(slash + 1) < sizeof comp) {
            snprintf(comp, sizeof comp, "%s", slash + 1);
            hit = dir_lookup_ci(path, comp, sizeof comp);
        }
        *slash = '/';
        if (parent_ok) {
            if (hit) strcpy(slash + 1, comp);
            return hit;
        }
    }
    char out[1024];
    size_t on = 0;
    const char *p = path;
    if (prefix_len > 0 && prefix_len < sizeof out - 2 && path[prefix_len] == '/') {
        memcpy(out, path, prefix_len + 1);
        on = prefix_len + 1;
        out[on] = 0;
        p = path + prefix_len + 1;
    } else if (*p == '/') {
        out[on++] = '/';
        p++;
        out[on] = 0;
    } else {
        out[0] = 0;
    }
    int found = 1;
    while (*p) {
        const char *e = strchr(p, '/');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        char comp[260];
        if (len >= sizeof comp) return 0;
        memcpy(comp, p, len);
        comp[len] = 0;
        if (found) {
            char probe[1024];
            snprintf(probe, sizeof probe, "%s%s", on ? out : "./", comp);
            if (stat(probe, &st) != 0) {
                char dirbuf[1024];
                if (on > 1 && out[on - 1] == '/') {
                    memcpy(dirbuf, out, on - 1);
                    dirbuf[on - 1] = 0;
                } else {
                    snprintf(dirbuf, sizeof dirbuf, "%s", on ? out : ".");
                }
                if (!dir_lookup_ci(dirbuf, comp, sizeof comp)) {
                    found = 0;
                    if (e) negdir_add(probe); /* missing intermediate directory */
                }
            }
        }
        on += (size_t)snprintf(out + on, sizeof out - on, "%s%s", comp, e ? "/" : "");
        p = e ? e + 1 : p + len;
    }
    strcpy(path, out);
    return found;
}

static int resolve_ci(char *path) { return resolve_ci_from(path, 0); }

/* If (root, rel) targets inside Data/, returns pointer to the Data-relative path.
 * Sets *bogus_data_data = 1 for Skyrim's bogus DATA/DATA/... probe so we reject it in 0 syscalls. */
static const char *data_rel_of(const char *root, const char *rel, int *bogus_data_data) {
    if (bogus_data_data) *bogus_data_data = 0;
    if (root && root != g_game_dir) return NULL;
    while (*rel == '\\' || *rel == '/' || (rel[0] == '.' && (rel[1] == '\\' || rel[1] == '/'))) {
        if (rel[0] == '.') rel += 2;
        else rel++;
    }
    if (strncasecmp(rel, "data", 4)) return NULL;
    if (rel[4] == 0) return rel + 4;
    if (rel[4] != '\\' && rel[4] != '/') return NULL;
    const char *sub = rel + 5;
    while (*sub == '\\' || *sub == '/' || (sub[0] == '.' && (sub[1] == '\\' || sub[1] == '/'))) {
        if (sub[0] == '.') sub += 2;
        else sub++;
    }
    if (!strncasecmp(sub, "data\\", 5) || !strncasecmp(sub, "data/", 5)) {
        if (bogus_data_data) *bogus_data_data = 1;
        return NULL;
    }
    return sub;
}

int rt_host_path(const char *win, char *out, size_t outsz) {
    char tmp[1024];
    size_t n = 0;
    const char *p = win;
    if (p[0] && p[1] == ':') p += 2;
    for (; *p && n < sizeof tmp - 1; p++) tmp[n++] = *p == '/' ? '\\' : *p;
    tmp[n] = 0;
    const char *rel = tmp;
    const char *root = NULL;
    if (!strncasecmp(tmp, k_win_game_prefix, strlen(k_win_game_prefix))) {
        root = g_game_dir;
        rel = tmp + strlen(k_win_game_prefix);
    } else if (!strncasecmp(tmp, k_win_user_prefix, strlen(k_win_user_prefix))) {
        root = g_save_dir;
        rel = tmp + strlen(k_win_user_prefix);
    } else if (tmp[0] == '\\') {
        root = g_save_dir; /* unknown absolute path: sandbox it */
        rel = tmp + 1;
    }
    /* Fast O(1) in-memory VFS lookup for all Data/ files (0 FUSE syscalls on both hits and misses). */
    if (g_vfs_ready) {
        int bogus = 0;
        const char *drel = data_rel_of(root, rel, &bogus);
        if (bogus) {
            snprintf(out, outsz, "%s/%s", g_game_dir, rel);
            for (char *q = out; *q; q++) if (*q == '\\') *q = '/';
            return 0;
        }
        if (drel && *drel) {
            if (vfs_index_find(drel, out, outsz)) {
                static uint32_t s_vfs_hits;
                if (g_nvfs_mods > 0 && strstr(out, "/port/mods/") &&
                    (++s_vfs_hits <= 12 || strcasestr(drel, "translate_") || strcasestr(drel, ".strings")))
                    LOG("vfs override: %s -> %s", drel, out);
                return 1;
            }
            /* Not in RAM index: prepare default vanilla path (for O_CREAT writes) and return miss immediately. */
            snprintf(out, outsz, "%s/Data/%s", g_game_dir, drel);
            for (char *q = out; *q; q++) if (*q == '\\') *q = '/';
            return 0;
        }
    }
    size_t prefix_len = 0;
    if (root) {
        prefix_len = strlen(root);
        snprintf(out, outsz, "%s/%s", root, rel);
    } else {
        snprintf(out, outsz, "%s", rel);
    }
    for (char *q = out; *q; q++) if (*q == '\\') *q = '/';
    return resolve_ci_from(out, prefix_len);
}

static void mkdirs_for(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *q = tmp + 1; *q; q++)
        if (*q == '/') { *q = 0; mkdir(tmp, 0755); *q = '/'; }
    negdir_clear();
}

SHIM(CreateFileA) {
    const char *name = GSTR(ARG(0));
    uint32_t access = ARG(1), disp = ARG(4);
    char host[1024];
    int exists = rt_host_path(name, host, sizeof host);
    int fl = 0;
    if ((access & 0xC0000000u) == 0xC0000000u || (access & 0x10000000u)) fl = O_RDWR;
    else if (access & 0x40000000u) fl = O_WRONLY;
    else fl = O_RDONLY;
    switch (disp) {
    case 1: fl |= O_CREAT | O_EXCL; break;   /* CREATE_NEW */
    case 2: fl |= O_CREAT | O_TRUNC; break;  /* CREATE_ALWAYS */
    case 3: break;                           /* OPEN_EXISTING */
    case 4: fl |= O_CREAT; break;            /* OPEN_ALWAYS */
    case 5: fl |= O_TRUNC; break;            /* TRUNCATE_EXISTING */
    }
    if (!exists && !(fl & O_CREAT)) {
        TRACE("CreateFileA miss (fast): %s", name);
        rt_set_last_error(c, ERROR_FILE_NOT_FOUND);
        RET(INVALID_HANDLE, 7);
    }
    if (fl & O_CREAT) mkdirs_for(host);
    const char *ext = strrchr(host, '.');
    int bsa = fl == O_RDONLY && ext && (!strcasecmp(ext, ".bsa") || !strcasecmp(ext, ".esm")), bsa_first = 0;
    off_t cached_sz = -1;
    const uint8_t *mm_base = NULL;
    int fd = bsa ? bsa_open(host, &bsa_first, &cached_sz, &mm_base) : open(host, fl, 0644);
    if (bsa && bsa_first < 0) bsa = 0;
    TRACE("CreateFileA %s -> %s fd=%d", name, host, fd);
    if (fd >= 0 && (fl & O_ACCMODE) == O_RDONLY && strstr(host, "/CachedShaders/")) {
        static uint32_t s_cache_hits;
        if (++s_cache_hits % 100 == 1)
            LOG("shader cache: %u loaded (e.g. %s)", s_cache_hits, strrchr(host, '/') + 1);
    }
    { const char *x = strrchr(host, '.');
      if (x && (!strcasecmp(x, ".esm") || !strcasecmp(x, ".esp") || (!strcasecmp(x, ".bsa") && (!bsa || bsa_first))))
          LOG("CreateFileA %s -> fd %d", host, fd); }
    if (fl & (O_WRONLY | O_RDWR))
        TRACE("CreateFileA %s (write, disposition %u) -> fd %d", host, disp, fd);
    if (fd >= 0 && (fl & O_CREAT)) {
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", host);
        char *sl = strrchr(dir, '/');
        if (sl) { *sl = 0; dircache_forget(dir); }
        /* Register newly created file inside Data/ into the in-memory VFS index */
        const char *dp = strcasestr(host, "/data/");
        if (dp && !strncasecmp(host, g_game_dir, strlen(g_game_dir)))
            vfs_index_put(dp + 6, host);
    }
    if (fd < 0) {
        static uint32_t s_cache_misses;
        if (errno == ENOENT && strstr(host, "/CachedShaders/")) {
            snprintf(g_last_cache_miss, sizeof g_last_cache_miss, "%s", strrchr(host, '/') + 1);
            if (++s_cache_misses % 500 == 1)
                LOG("shader cache: %u not cached yet (e.g. %s)", s_cache_misses, strrchr(host, '/') + 1);
        } else
            TRACE("CreateFileA failed: %s (%s)", name, host);
        rt_set_last_error(c, errno == ENOENT ? ERROR_FILE_NOT_FOUND : ERROR_ACCESS_DENIED);
        RET(INVALID_HANDLE, 7);
    }
    GFile *f = calloc(1, sizeof *f);
    f->fd = fd;
    f->shared = bsa;
    f->cached_size = cached_sz;
    f->mmap_base = mm_base;
    if (cached_sz < 0 && (fl & O_ACCMODE) == O_RDONLY) {
        struct stat st;
        if (fstat(fd, &st) == 0) f->cached_size = st.st_size;
    }
    snprintf(f->path, sizeof f->path, "%s", host);
    rt_set_last_error(c, exists && (disp == 2 || disp == 4) ? ERROR_ALREADY_EXISTS : 0);
    RET(h_new(H_FILE, f), 7);
}

#define STD_IN 0x10u
#define STD_OUT 0x14u
#define STD_ERR 0x18u

SHIM(ReadFile) {
    GFile *f = h_get(ARG(0), H_FILE);
    uint32_t buf = ARG(1), n = ARG(2), ov = ARG(4);
    if (!f) { if (ARG(3)) M32(ARG(3)) = 0; rt_set_last_error(c, ERROR_INVALID_HANDLE); RET(0, 5); }
    ssize_t r;
    if (f->mmap_base && f->cached_size > 0) {
        off_t off = ov ? ((off_t)M32(ov + 8) | ((off_t)M32(ov + 12) << 32)) : f->pos;
        if (off < 0 || off >= f->cached_size) r = 0;
        else {
            size_t avail = (size_t)(f->cached_size - off);
            size_t take = (size_t)n < avail ? (size_t)n : avail;
            if (take) memcpy(MEM + buf, f->mmap_base + off, take);
            r = (ssize_t)take;
            if (!ov) f->pos += r;
        }
    } else if (ov) r = pread(f->fd, MEM + buf, n, (off_t)M32(ov + 8) | ((off_t)M32(ov + 12) << 32));
    else if (f->shared) { r = pread(f->fd, MEM + buf, n, f->pos); if (r > 0) f->pos += r; }
    else r = read(f->fd, MEM + buf, n);
    if (r < 0) r = 0;
    if (ARG(3)) M32(ARG(3)) = (uint32_t)r;
    if (ov) {
        M32(ov) = 0;
        M32(ov + 4) = (uint32_t)r;
        if (M32(ov + 16)) { Waitable *w = h_get(M32(ov + 16), H_EVENT); if (w) w_signal(w); }
    }
    RET(1, 5);
}

/* ReadFileEx / WriteFileEx: the transfer is done at once, and the
 * completion routine is queued as an APC of the calling thread, run by its
 * next alertable SleepEx (Skyrim's file streaming waits that way). */
typedef struct { uint32_t fn, err, bytes, ov; } Apc;
static __thread Apc t_apc[64];
static __thread int t_napc;
static uint32_t file_ex(CPU *c, int write) {
    GFile *f = h_get(ARG(0), H_FILE);
    uint32_t buf = ARG(1), n = ARG(2), ov = ARG(3), fn = ARG(4);
    if (!f || !ov) { rt_set_last_error(c, ERROR_INVALID_HANDLE); return 0; }
    off_t off = (off_t)M32(ov + 8) | ((off_t)M32(ov + 12) << 32);
    ssize_t r;
    if (!write && f->mmap_base && f->cached_size > 0) {
        if (off < 0 || off >= f->cached_size) r = 0;
        else {
            size_t avail = (size_t)(f->cached_size - off);
            size_t take = (size_t)n < avail ? (size_t)n : avail;
            if (take) memcpy(MEM + buf, f->mmap_base + off, take);
            r = (ssize_t)take;
        }
    } else {
        r = write ? pwrite(f->fd, MEM + buf, n, off) : pread(f->fd, MEM + buf, n, off);
    }
    uint32_t err = r < 0 ? 30 /* ERROR_READ_FAULT */ : (!write && r == 0 && n) ? 38 /* ERROR_HANDLE_EOF */ : 0;
    if (r < 0) r = 0;
    M32(ov) = err ? 0xC0000011u : 0;
    M32(ov + 4) = (uint32_t)r;
    if (t_napc >= 64) rt_fatal("APC queue full");
    t_apc[t_napc++] = (Apc){fn, err, (uint32_t)r, ov};
    return 1;
}
SHIM(ReadFileEx) { RET(file_ex(c, 0), 5); }
SHIM(WriteFileEx) { RET(file_ex(c, 1), 5); }
static int run_apcs(CPU *c) {
    int ran = 0;
    while (t_napc) {
        Apc a = t_apc[0];
        memmove(t_apc, t_apc + 1, --t_napc * sizeof(Apc));
        uint32_t args[3] = {a.err, a.bytes, a.ov};
        if (a.fn) rt_invoke(c, a.fn, 3, args);
        ran = 1;
    }
    return ran;
}
SHIM(SleepEx) {
    uint32_t ms = ARG(0), alertable = ARG(1);
    if (alertable && run_apcs(c)) RET(0xC0, 2);  /* WAIT_IO_COMPLETION */
    if (ms == 0xFFFFFFFFu) ms = 1;  /* nothing else can queue an APC for us */
    rt_sleep_ms(ms);
    RET(0, 2);
}

SHIM(WriteFile) {
    uint32_t h = ARG(0), buf = ARG(1), n = ARG(2);
    ssize_t r;
    if (h == STD_OUT || h == STD_ERR) r = write(2, MEM + buf, n);
    else {
        GFile *f = h_get(h, H_FILE);
        if (!f) RET(0, 5);
        r = write(f->fd, MEM + buf, n);
    }
    if (ARG(3)) M32(ARG(3)) = r < 0 ? 0 : (uint32_t)r;
    RET(r >= 0, 5);
}

/* lseek, or the handle's own position for a shared BSA fd */
static off_t shared_seek(GFile *f, int64_t off, uint32_t how) {
    if (!f->shared) return lseek(f->fd, off, how == 0 ? SEEK_SET : how == 1 ? SEEK_CUR : SEEK_END);
    int64_t base;
    if (how == 0) base = 0;
    else if (how == 1) base = f->pos;
    else if (f->cached_size >= 0) base = f->cached_size;
    else { struct stat st; base = fstat(f->fd, &st) ? 0 : st.st_size; }
    if (base + off < 0) return -1;
    return f->pos = base + off;
}

SHIM(SetFilePointer) {
    GFile *f = h_get(ARG(0), H_FILE);
    if (!f) RET(0xFFFFFFFFu, 4);
    int64_t off = (int32_t)ARG(1);
    if (ARG(2)) off = (int64_t)(((uint64_t)M32(ARG(2)) << 32) | ARG(1));
    off_t r = shared_seek(f, off, ARG(3));
    if (ARG(2)) M32(ARG(2)) = (uint32_t)((uint64_t)r >> 32);
    RET((uint32_t)r, 4);
}

SHIM(SetFilePointerEx) {
    GFile *f = h_get(ARG(0), H_FILE);
    if (!f) RET(0, 5);
    int64_t off = (int64_t)(((uint64_t)ARG(2) << 32) | ARG(1));
    off_t r = shared_seek(f, off, ARG(4));
    if (ARG(3)) { M32(ARG(3)) = (uint32_t)r; M32(ARG(3) + 4) = (uint32_t)((uint64_t)r >> 32); }
    RET(r >= 0, 5);
}

SHIM(GetFileSize) {
    GFile *f = h_get(ARG(0), H_FILE);
    if (!f) RET(0xFFFFFFFFu, 2);
    off_t sz = f->cached_size;
    if (sz < 0) {
        struct stat st;
        if (fstat(f->fd, &st)) RET(0xFFFFFFFFu, 2);
        sz = st.st_size;
    }
    if (ARG(1)) M32(ARG(1)) = (uint32_t)((uint64_t)sz >> 32);
    RET((uint32_t)sz, 2);
}

SHIM(GetFileType) {
    uint32_t h = ARG(0);
    if (h == STD_IN || h == STD_OUT || h == STD_ERR) RET(2, 1);
    RET(h_get(h, H_FILE) ? 1 : 0, 1);
}

SHIM(FlushFileBuffers) { RET(1, 1); }
SHIM(SetEndOfFile) {
    GFile *f = h_get(ARG(0), H_FILE);
    if (!f) RET(0, 1);
    off_t pos = lseek(f->fd, 0, SEEK_CUR);
    RET(ftruncate(f->fd, pos) == 0, 1);
}

SHIM(CloseHandle) {
    uint32_t h = ARG(0);
    struct HObj *s = h_slot(h);
    if (!s) RET(0, 1);
    if (s->type == H_FILE) {
        GFile *f = s->obj;
        if (!f->shared) close(f->fd);  /* shared BSA fds stay open */
        free(f);
    }
    /* waitables may still be referenced by running threads: leak them */
    pthread_mutex_lock(&g_hlock);
    s->type = H_FREE;
    s->obj = NULL;
    pthread_mutex_unlock(&g_hlock);
    RET(1, 1);
}

static void unix_to_filetime(time_t t, uint32_t a) {
    uint64_t ft = ((uint64_t)t + 11644473600ull) * 10000000ull;
    M32(a) = (uint32_t)ft;
    M32(a + 4) = (uint32_t)(ft >> 32);
}

static uint32_t attrs_of(struct stat *st) {
    return S_ISDIR(st->st_mode) ? 0x10 : 0x80;
}

SHIM(GetFileAttributesA) {
    char host[1024];
    struct stat st;
    if (!rt_host_path(GSTR(ARG(0)), host, sizeof host) || stat(host, &st)) {
        rt_set_last_error(c, ERROR_FILE_NOT_FOUND);
        RET(0xFFFFFFFFu, 1);
    }
    RET(attrs_of(&st), 1);
}

SHIM(GetFileAttributesExA) {
    char host[1024];
    struct stat st;
    uint32_t out = ARG(2);
    if (!rt_host_path(GSTR(ARG(0)), host, sizeof host) || stat(host, &st)) {
        TRACE("GetFileAttributesExA failed: %s (%s): %s", GSTR(ARG(0)), host, strerror(errno));
        rt_set_last_error(c, ERROR_FILE_NOT_FOUND);
        RET(0, 3);
    }
    M32(out) = attrs_of(&st);
    unix_to_filetime(st.st_mtime, out + 4);
    unix_to_filetime(st.st_mtime, out + 12);
    unix_to_filetime(st.st_mtime, out + 20);
    M32(out + 28) = (uint32_t)((uint64_t)st.st_size >> 32);
    M32(out + 32) = (uint32_t)st.st_size;
    RET(1, 3);
}

SHIM(DeleteFileA) {
    char host[1024];
    rt_host_path(GSTR(ARG(0)), host, sizeof host);
    int ok = unlink(host) == 0;
    if (ok) {
        const char *dp = strcasestr(host, "/data/");
        if (dp && !strncasecmp(host, g_game_dir, strlen(g_game_dir)))
            vfs_index_remove(dp + 6);
    }
    RET(ok, 1);
}
SHIM(MoveFileA) {
    char a[1024], b[1024];
    rt_host_path(GSTR(ARG(0)), a, sizeof a);
    rt_host_path(GSTR(ARG(1)), b, sizeof b);
    int ok = rename(a, b) == 0;
    LOG("MoveFileA %s -> %s: %s", a, b, ok ? "ok" : strerror(errno));
    RET(ok, 2);
}
SHIM(CreateDirectoryA) {
    char host[1024];
    rt_host_path(GSTR(ARG(0)), host, sizeof host);
    mkdirs_for(host);
    int ok = mkdir(host, 0755) == 0;
    if (ok) negdir_clear();
    if (!ok && errno == EEXIST) rt_set_last_error(c, ERROR_ALREADY_EXISTS);
    RET(ok, 2);
}

static int gfind_seen_add(GFind *g, const char *name) {
    for (int i = 0; i < g->nseen; i++)
        if (!strcasecmp(g->seen[i], name)) return 1;
    if (g->nseen == g->capseen) {
        g->capseen = g->capseen ? g->capseen * 2 : 64;
        g->seen = realloc(g->seen, sizeof(char *) * (size_t)g->capseen);
    }
    g->seen[g->nseen++] = strdup(name);
    return 0;
}

static void gfind_free(GFind *g) {
    for (int i = 0; i < g->ndirs; i++) if (g->dirs[i]) closedir(g->dirs[i]);
    for (int i = 0; i < g->nseen; i++) free(g->seen[i]);
    free(g->seen);
    free(g);
}

static int find_next(GFind *g, uint32_t out) {
    while (g->cur < g->ndirs) {
        DIR *d = g->dirs[g->cur];
        int dfd = dirfd(d);
        struct dirent *de;
        while ((de = readdir(d))) {
            if (fnmatch(g->pat, de->d_name, FNM_CASEFOLD)) continue;
            if (g->ndirs > 1) {
                if ((!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) && g->cur > 0) continue;
                if (gfind_seen_add(g, de->d_name)) continue;
            }
            struct stat st;
            if (fstatat(dfd, de->d_name, &st, 0)) continue;
            memset(MEM + out, 0, 320);
            M32(out) = attrs_of(&st);
            unix_to_filetime(st.st_mtime, out + 4);
            unix_to_filetime(st.st_mtime, out + 12);
            unix_to_filetime(st.st_mtime, out + 20);
            M32(out + 28) = (uint32_t)((uint64_t)st.st_size >> 32);
            M32(out + 32) = (uint32_t)st.st_size;
            snprintf((char *)MEM + out + 44, 260, "%s", de->d_name);
            return 1;
        }
        g->cur++;
    }
    return 0;
}

SHIM(FindFirstFileA) {
    const char *win = GSTR(ARG(0));
    char win_dir[1024], pat[260] = "*";
    snprintf(win_dir, sizeof win_dir, "%s", win);
    char *sep = NULL;
    for (char *q = win_dir; *q; q++) if (*q == '\\' || *q == '/') sep = q;
    if (sep) {
        snprintf(pat, sizeof pat, "%s", sep + 1);
        *sep = 0;
    } else {
        snprintf(pat, sizeof pat, "%s", win_dir);
        strcpy(win_dir, ".");
    }
    if (!strcmp(pat, "*.*")) strcpy(pat, "*");

    GFind *g = calloc(1, sizeof *g);
    snprintf(g->pat, sizeof g->pat, "%s", pat);

    /* If searching inside Data/, merge active mod folders (highest priority first) + base Data/. */
    char tmp[1024];
    size_t tn = 0;
    const char *wp = win_dir;
    if (wp[0] && wp[1] == ':') wp += 2;
    for (; *wp && tn < sizeof tmp - 1; wp++) tmp[tn++] = *wp == '/' ? '\\' : *wp;
    tmp[tn] = 0;
    const char *rel = tmp;
    const char *root = NULL;
    if (!strncasecmp(tmp, k_win_game_prefix, strlen(k_win_game_prefix))) {
        root = g_game_dir;
        rel = tmp + strlen(k_win_game_prefix);
    } else if (!strncasecmp(tmp, k_win_user_prefix, strlen(k_win_user_prefix))) {
        root = g_save_dir;
        rel = tmp + strlen(k_win_user_prefix);
    } else if (tmp[0] == '\\') {
        root = g_save_dir;
        rel = tmp + 1;
    }

    const char *drel = g_nvfs_mods > 0 ? data_rel_of(root, rel, NULL) : NULL;
    if (drel != NULL) {
        char sub[1024];
        size_t sl = 0;
        for (const char *q = drel; *q && sl < sizeof sub - 1; q++)
            sub[sl++] = (*q == '\\') ? '/' : *q;
        while (sl > 0 && sub[sl - 1] == '/') sl--;
        sub[sl] = 0;
        for (int i = g_nvfs_mods - 1; i >= 0 && g->ndirs < 129; i--) {
            char cand[1024];
            if (sl) snprintf(cand, sizeof cand, "%s/%s", g_mod_dirs[i], sub);
            else snprintf(cand, sizeof cand, "%s", g_mod_dirs[i]);
            if (resolve_ci_from(cand, g_mod_dir_len[i])) {
                DIR *d = opendir(cand);
                if (d) g->dirs[g->ndirs++] = d;
            }
        }
        /* Always append vanilla Data/<subpath> last */
        char base_dir[1024];
        if (sl) snprintf(base_dir, sizeof base_dir, "%s/Data/%s", g_game_dir, sub);
        else snprintf(base_dir, sizeof base_dir, "%s/Data", g_game_dir);
        if (resolve_ci_from(base_dir, strlen(g_game_dir))) {
            DIR *d = opendir(base_dir);
            if (d) g->dirs[g->ndirs++] = d;
        }
    } else {
        char host_dir[1024];
        rt_host_path(win_dir, host_dir, sizeof host_dir);
        DIR *d = opendir(host_dir);
        if (d) g->dirs[g->ndirs++] = d;
    }

    TRACE("FindFirstFileA %s -> %d dir(s) pat=%s", win, g->ndirs, g->pat);
    if (!g->ndirs || !find_next(g, ARG(1))) {
        gfind_free(g);
        rt_set_last_error(c, ERROR_FILE_NOT_FOUND);
        RET(INVALID_HANDLE, 2);
    }
    RET(h_new(H_FIND, g), 2);
}
SHIM(FindNextFileA) {
    GFind *g = h_get(ARG(0), H_FIND);
    if (!g || !find_next(g, ARG(1))) { rt_set_last_error(c, ERROR_NO_MORE_FILES); RET(0, 2); }
    RET(1, 2);
}
SHIM(FindClose) {
    struct HObj *s = h_slot(ARG(0));
    if (s && s->type == H_FIND) {
        GFind *g = (GFind *)s->obj;
        pthread_mutex_lock(&g_hlock);
        s->type = H_FREE;
        s->obj = NULL;
        pthread_mutex_unlock(&g_hlock);
        gfind_free(g);
    }
    RET(1, 1);
}

/* ===================== heap / virtual memory ===================== */
#define HEAP_HANDLE 0x00150000u
SHIM(GetProcessHeap) { RET(HEAP_HANDLE, 0); }
/* Private heaps. D3DCompiler creates a heap per compile (HeapCreate), allocates
   from it and frees everything with HeapDestroy, so heaps created from its
   code are tracked: each block gets a 16-byte header {next, prev, heap, magic}
   linking it into its heap, and HeapDestroy frees whatever is left. Heaps
   created elsewhere keep the old behaviour (one shared handle, never freed). */
#define PHEAP_BASE  0x7FFE0000u   /* handle = PHEAP_BASE + id * 16, never dereferenced */
#define PHEAP_MAX   256
#define PHEAP_MAGIC 0x48504541u
static uint32_t g_pheap_head[PHEAP_MAX];
static uint8_t g_pheap_used[PHEAP_MAX];
static pthread_mutex_t g_pheap_mu = PTHREAD_MUTEX_INITIALIZER;
static int pheap_id(uint32_t h) {
    if (h < PHEAP_BASE || (h - PHEAP_BASE) % 16 || (h - PHEAP_BASE) / 16 >= PHEAP_MAX) return -1;
    int id = (int)((h - PHEAP_BASE) / 16);
    return g_pheap_used[id] ? id : -1;
}
static uint32_t pheap_alloc(int id, uint32_t n) {
    uint32_t b = gmalloc(n + 16);
    if (!b) return 0;
    pthread_mutex_lock(&g_pheap_mu);
    uint32_t head = g_pheap_head[id];
    M32(b) = head; M32(b + 4) = 0; M32(b + 8) = (uint32_t)id; M32(b + 12) = PHEAP_MAGIC ^ b;
    if (head) M32(head + 4) = b;
    g_pheap_head[id] = b;
    pthread_mutex_unlock(&g_pheap_mu);
    return b + 16;
}
static int pheap_owns(int id, uint32_t p) {
    return p >= 16 && M32(p - 16 + 12) == (PHEAP_MAGIC ^ (p - 16)) && M32(p - 16 + 8) == (uint32_t)id;
}
static void pheap_free(int id, uint32_t p) {
    uint32_t b = p - 16;
    pthread_mutex_lock(&g_pheap_mu);
    uint32_t nx = M32(b), pv = M32(b + 4);
    if (pv) M32(pv) = nx; else g_pheap_head[id] = nx;
    if (nx) M32(nx + 4) = pv;
    M32(b + 12) = 0;
    pthread_mutex_unlock(&g_pheap_mu);
    gfree(b);
}
SHIM(HeapCreate) {
    uint32_t ret = M32(c->r[4]);
    if (ret >= 0x09000000u && ret < 0x0A000000u) {  /* D3DCompiler_43 */
        pthread_mutex_lock(&g_pheap_mu);
        for (int id = 0; id < PHEAP_MAX; id++)
            if (!g_pheap_used[id]) {
                g_pheap_used[id] = 1;
                g_pheap_head[id] = 0;
                pthread_mutex_unlock(&g_pheap_mu);
                RET(PHEAP_BASE + (uint32_t)id * 16, 3);
            }
        pthread_mutex_unlock(&g_pheap_mu);
    }
    RET(HEAP_HANDLE + 0x10000, 3);
}
SHIM(HeapDestroy) {
    int id = pheap_id(ARG(0));
    if (id >= 0) {
        pthread_mutex_lock(&g_pheap_mu);
        uint32_t b = g_pheap_head[id];
        g_pheap_head[id] = 0;
        g_pheap_used[id] = 0;
        pthread_mutex_unlock(&g_pheap_mu);
        while (b) {
            uint32_t nx = M32(b);
            M32(b + 12) = 0;
            gfree(b);
            b = nx;
        }
    }
    RET(1, 1);
}
SHIM(HeapAlloc) {
    uint32_t n = ARG(2);
    int id = pheap_id(ARG(0));
    uint32_t p = id >= 0 ? pheap_alloc(id, n ? n : 1) : gmalloc(n ? n : 1);
    if (p && (ARG(1) & 8)) memset(MEM + p, 0, n);
    RET(p, 3);
}
SHIM(HeapFree) {
    uint32_t p = ARG(2);
    int id = pheap_id(ARG(0));
    if (p && id >= 0 && pheap_owns(id, p)) pheap_free(id, p);
    else gfree(p);
    RET(1, 3);
}
SHIM(HeapSize) {
    uint32_t p = ARG(2);
    int id = pheap_id(ARG(0));
    RET(id >= 0 && pheap_owns(id, p) ? gsize(p - 16) - 16 : gsize(p), 3);
}
SHIM(HeapReAlloc) {
    uint32_t old = ARG(2), n = ARG(3);
    int id = pheap_id(ARG(0));
    if (id >= 0 && pheap_owns(id, old)) {
        uint32_t osz = gsize(old - 16) - 16;
        if (n <= osz) RET(old, 4);
        if (ARG(1) & 0x10) RET(0, 4);  /* HEAP_REALLOC_IN_PLACE_ONLY */
        uint32_t p = pheap_alloc(id, n);
        if (p) {
            memcpy(MEM + p, MEM + old, osz);
            if (ARG(1) & 8) memset(MEM + p + osz, 0, n - osz);
            pheap_free(id, old);
        }
        RET(p, 4);
    }
    uint32_t osz = gsize(old);
    uint32_t p = grealloc(old, n);
    if (p && (ARG(1) & 8) && n > osz) memset(MEM + p + osz, 0, n - osz);
    RET(p, 4);
}
SHIM(VirtualAlloc) {
    uint32_t p = gvalloc(ARG(0), ARG(1));
    if (!p || ARG(1) >= (4u << 20)) LOG("VirtualAlloc(%08x, %u, %x) = %08x", ARG(0), ARG(1), ARG(2), p);
    RET(p, 4);
}
SHIM(VirtualFree) {
    if (ARG(2) & 0x8000) gvfree(ARG(0));
    RET(1, 3);
}

/* ===================== interlocked ===================== */
SHIM(InterlockedIncrement) { uint32_t r_ = __atomic_add_fetch((uint32_t *)(MEM + ARG(0)), 1, __ATOMIC_SEQ_CST); RET(r_, 1); }
SHIM(InterlockedDecrement) { uint32_t r_ = __atomic_sub_fetch((uint32_t *)(MEM + ARG(0)), 1, __ATOMIC_SEQ_CST); RET(r_, 1); }
SHIM(InterlockedExchange) { uint32_t r_ = __atomic_exchange_n((uint32_t *)(MEM + ARG(0)), ARG(1), __ATOMIC_SEQ_CST); RET(r_, 2); }

/* ===================== time ===================== */
static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
#if defined(__aarch64__)
static inline uint64_t aarch64_cntvct(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}
static inline uint64_t aarch64_cntfrq(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
}
#endif
SHIM(GetTickCount) {
#if defined(__aarch64__)
    static uint64_t s_frq;
    if (!s_frq) s_frq = aarch64_cntfrq();
    if (s_frq) RET((uint32_t)((aarch64_cntvct() * 1000ull) / s_frq), 0);
#endif
    RET((uint32_t)(now_ns() / 1000000), 0);
}
SHIM(QueryPerformanceCounter) {
#if defined(__aarch64__)
    uint64_t t = aarch64_cntvct();
#else
    uint64_t t = now_ns() / 100;
#endif
    M32(ARG(0)) = (uint32_t)t;
    M32(ARG(0) + 4) = (uint32_t)(t >> 32);
    RET(1, 1);
}
SHIM(QueryPerformanceFrequency) {
#if defined(__aarch64__)
    uint64_t f = aarch64_cntfrq();
    M32(ARG(0)) = (uint32_t)f;
    M32(ARG(0) + 4) = (uint32_t)(f >> 32);
#else
    M32(ARG(0)) = 10000000;
    M32(ARG(0) + 4) = 0;
#endif
    RET(1, 1);
}
SHIM(GetSystemTimeAsFileTime) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    uint64_t ft = ((uint64_t)tv.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)tv.tv_usec * 10;
    M32(ARG(0)) = (uint32_t)ft;
    M32(ARG(0) + 4) = (uint32_t)(ft >> 32);
    RET(0, 1);
}
SHIM(FileTimeToLocalFileTime) {
    M32(ARG(1)) = M32(ARG(0));
    M32(ARG(1) + 4) = M32(ARG(0) + 4);
    RET(1, 2);
}
SHIM(FileTimeToSystemTime) {
    uint64_t ft = M32(ARG(0)) | ((uint64_t)M32(ARG(0) + 4) << 32);
    time_t t = (time_t)(ft / 10000000ull - 11644473600ull);
    struct tm tm;
    gmtime_r(&t, &tm);
    uint32_t o = ARG(1);
    M16(o) = (uint16_t)(tm.tm_year + 1900);
    M16(o + 2) = (uint16_t)(tm.tm_mon + 1);
    M16(o + 4) = (uint16_t)tm.tm_wday;
    M16(o + 6) = (uint16_t)tm.tm_mday;
    M16(o + 8) = (uint16_t)tm.tm_hour;
    M16(o + 10) = (uint16_t)tm.tm_min;
    M16(o + 12) = (uint16_t)tm.tm_sec;
    M16(o + 14) = (uint16_t)((ft / 10000) % 1000);
    RET(1, 2);
}
SHIM(GetTimeZoneInformation) {
    memset(MEM + ARG(0), 0, 172);
    RET(0, 1);
}

/* ===================== process / environment ===================== */
static uint32_t g_cmdline, g_env, g_envw;

SHIM(GetCommandLineA) { RET(g_cmdline, 0); }
SHIM(GetEnvironmentStrings) { RET(g_env, 0); }
SHIM(GetEnvironmentStringsW) { RET(g_envw, 0); }
SHIM(FreeEnvironmentStringsA) { RET(1, 1); }
SHIM(FreeEnvironmentStringsW) { RET(1, 1); }
SHIM(SetEnvironmentVariableA) { RET(1, 2); }
SHIM(ExpandEnvironmentStringsA) {
    const char *s = GSTR(ARG(0));
    uint32_t n = (uint32_t)strlen(s) + 1;
    if (ARG(1) && ARG(2) >= n) memcpy(MEM + ARG(1), s, n);
    RET(n, 3);
}
SHIM(GetStartupInfoA) {
    memset(MEM + ARG(0), 0, 68);
    M32(ARG(0)) = 68;
    RET(0, 1);
}
SHIM(GetStdHandle) {
    int32_t n = (int32_t)ARG(0);
    RET(n == -10 ? STD_IN : n == -11 ? STD_OUT : STD_ERR, 1);
}
SHIM(SetStdHandle) { RET(1, 2); }
SHIM(SetHandleCount) { RET(ARG(0), 1); }
SHIM(GetVersionExA) {
    uint32_t v = ARG(0);
    uint32_t sz = M32(v);
    memset(MEM + v + 4, 0, sz - 4);
    M32(v + 4) = 5;    /* Windows XP */
    M32(v + 8) = 1;
    M32(v + 12) = 2600;
    M32(v + 16) = 2;   /* VER_PLATFORM_WIN32_NT */
    strcpy((char *)MEM + v + 20, "Service Pack 3");
    if (sz >= 156) { M16(v + 148) = 3; M16(v + 154) = 1; }
    RET(1, 1);
}
SHIM(VerifyVersionInfoA) { RET(1, 4); }
SHIM(VerSetConditionMask) {
    /* ULONGLONG ConditionMask passed as 2 dwords, then 2 more args; returns in edx:eax */
    c->r[2] = ARG(1);
    RET(ARG(0), 4);
}
SHIM(IsDebuggerPresent) { RET(0, 0); }
SHIM(GetLastError) { RET(rt_get_last_error(c), 0); }
SHIM(SetLastError) { rt_set_last_error(c, ARG(0)); RET(0, 1); }
SHIM(SetUnhandledExceptionFilter) { RET(0, 1); }
SHIM(UnhandledExceptionFilter) { RET(0, 1); }
SHIM(SetConsoleCtrlHandler) { RET(1, 2); }
SHIM(OutputDebugStringA) { LOG("[guest] %s", GSTR(ARG(0))); RET(0, 1); }
SHIM(OutputDebugStringW) {
    char buf[512];
    uint32_t s = ARG(0);
    int i = 0;
    for (; i < 511 && M16(s + 2 * i); i++) buf[i] = (char)M16(s + 2 * i);
    buf[i] = 0;
    LOG("[guest] %s", buf);
    RET(0, 1);
}
SHIM(DebugBreak) { rt_fatal("guest DebugBreak"); }
SHIM(FatalAppExitA) { rt_fatal("FatalAppExit: %s", GSTR(ARG(1))); }
SHIM(ExitProcess) { LOG("ExitProcess(%u)", ARG(0)); fflush(NULL); _exit((int)ARG(0)); }
SHIM(TerminateProcess) { LOG("TerminateProcess(%u)", ARG(1)); fflush(NULL); _exit((int)ARG(1)); }
SHIM(RaiseException) {
    uint32_t code = ARG(0);
    if (code == 0x406D1388u) RET(0, 4);  /* MS_VC_EXCEPTION: SetThreadName for a debugger */
    if (code == 0xE06D7363u) {
        uint32_t args = ARG(3);
        rt_fatal("C++ exception thrown (object %08x, type info %08x)", args ? M32(args + 4) : 0, args ? M32(args + 8) : 0);
    }
    rt_fatal("RaiseException %08x", code);
}
SHIM(RtlUnwind) { rt_fatal("RtlUnwind called"); }

/* ===================== modules ===================== */
typedef struct { char name[64]; } GModule;
static uint32_t module_base(const char *n);
static const char *module_name_of(uint32_t base);
static uint32_t pseudo_module(const char *n);

/* GPU vendor and desktop-compositor DLLs: absent, as on non-NVIDIA PCs
 * (the game parses a loaded nvapi.dll's PE headers). */
static int module_absent(const char *n) {
    static const char *const k_absent[] = {"nvapi", "nvpowerapi", "dwmapi", NULL};
    for (int i = 0; k_absent[i]; i++)
        if (!strncasecmp(n, k_absent[i], strlen(k_absent[i]))) return 1;
    return 0;
}
SHIM(GetModuleHandleA) {
    const char *n = GSTR(ARG(0));
    if (!n) RET(GUEST_IMAGE_BASE, 1);
    if (module_absent(n)) RET(0, 1);
    if (module_base(n)) RET(module_base(n), 1);
    RET(pseudo_module(n), 1);
}
/* One pseudo-module handle per name: FreeLibrary is a no-op, and D3DX
 * loads d3d9.dll on every call. */
static struct { char name[64]; uint32_t h; } g_libs[64];
static int g_nlibs;
static pthread_mutex_t g_liblock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t pseudo_module(const char *n) {
    uint32_t h = 0;
    pthread_mutex_lock(&g_liblock);
    for (int i = 0; i < g_nlibs && !h; i++)
        if (!strcasecmp(g_libs[i].name, n)) h = g_libs[i].h;
    if (!h) {
        GModule *m = calloc(1, sizeof *m);
        snprintf(m->name, sizeof m->name, "%s", n);
        h = h_new(H_MODULE, m);
        if (g_nlibs < 64) {
            snprintf(g_libs[g_nlibs].name, sizeof g_libs[0].name, "%s", n);
            g_libs[g_nlibs++].h = h;
        }
    }
    pthread_mutex_unlock(&g_liblock);
    return h;
}
static uint32_t load_library(const char *n) {
    if (module_base(n)) return module_base(n);
    TRACE("LoadLibrary(%s)", n);
    if (module_absent(n)) return 0;
    return pseudo_module(n);
}
SHIM(LoadLibraryA) { RET(load_library(GSTR(ARG(0))), 1); }
SHIM(LoadLibraryW) {
    char buf[260];
    uint32_t s = ARG(0);
    int i = 0;
    for (; i < 259 && M16(s + 2 * i); i++) buf[i] = (char)M16(s + 2 * i);
    buf[i] = 0;
    RET(load_library(buf), 1);
}
SHIM(FreeLibrary) { RET(1, 1); }
SHIM(GetProcAddress) {
    GModule *m = h_get(ARG(0), H_MODULE);
    uint32_t pn = ARG(1);
    char name[64];
    if (pn < 0x10000) snprintf(name, sizeof name, "#%u", pn);
    else snprintf(name, sizeof name, "%s", GSTR(pn));
    const char *dll = m ? m->name : module_name_of(ARG(0)) ? module_name_of(ARG(0)) : GAME_EXE;
    uint32_t r = rt_import_opt(dll, name);
    TRACE("GetProcAddress(%s, %s) = %08x", dll, name, r);
    RET(r, 2);
}
SHIM(GetModuleFileNameA) {
    const char *p = GAME_WIN_DIR "\\" GAME_EXE;
    uint32_t n = ARG(2);
    snprintf((char *)MEM + ARG(1), n, "%s", p);
    RET(strlen(p) < n ? strlen(p) : n, 3);
}

/* ===================== console ===================== */
SHIM(GetConsoleCP) { RET(437, 0); }
SHIM(GetConsoleOutputCP) { RET(437, 0); }
SHIM(GetConsoleMode) { RET(0, 2); }
SHIM(WriteConsoleA) {
    fwrite(MEM + ARG(1), 1, ARG(2), stderr);
    if (ARG(3)) M32(ARG(3)) = ARG(2);
    RET(1, 5);
}
SHIM(WriteConsoleW) {
    for (uint32_t i = 0; i < ARG(2); i++) fputc((char)M16(ARG(1) + 2 * i), stderr);
    if (ARG(3)) M32(ARG(3)) = ARG(2);
    RET(1, 5);
}

/* ===================== code pages / locale (Latin-1 / 1252 approximation) ===================== */
SHIM(GetACP) { RET(1252, 0); }
SHIM(GetOEMCP) { RET(437, 0); }
SHIM(IsValidCodePage) { RET(1, 1); }
SHIM(GetCPInfo) {
    uint32_t o = ARG(1);
    memset(MEM + o, 0, 20);
    M32(o) = 1;
    M8(o + 4) = '?';
    RET(1, 2);
}
SHIM(MultiByteToWideChar) {
    uint32_t src = ARG(2), dst = ARG(4), cap = ARG(5);
    int32_t n = (int32_t)ARG(3);
    if (n < 0) n = (int32_t)strlen(GSTR(src)) + 1;
    if (!cap) RET(n, 6);
    int32_t k = n < (int32_t)cap ? n : (int32_t)cap;
    for (int32_t i = 0; i < k; i++) M16(dst + 2 * i) = M8(src + i);
    RET(k, 6);
}
SHIM(WideCharToMultiByte) {
    uint32_t src = ARG(2), dst = ARG(4), cap = ARG(5);
    int32_t n = (int32_t)ARG(3);
    if (n < 0) { n = 0; while (M16(src + 2 * n)) n++; n++; }
    if (ARG(7)) M32(ARG(7)) = 0;
    if (!cap) RET(n, 8);
    int32_t k = n < (int32_t)cap ? n : (int32_t)cap;
    for (int32_t i = 0; i < k; i++) {
        uint16_t w = M16(src + 2 * i);
        M8(dst + i) = w < 256 ? (uint8_t)w : '?';
    }
    RET(k, 8);
}
SHIM(GetUserDefaultLCID) { RET(0x409, 0); }
SHIM(GetUserDefaultLangID) { RET(0x409, 0); }
SHIM(GetUserGeoID) { RET(244, 1); } /* United States */
SHIM(IsValidLocale) { RET(1, 2); }
SHIM(EnumSystemLocalesA) { RET(1, 2); }
static const char *locale_info(uint32_t type) {
    switch (type & 0xFFFF) {
    case 0x1: return "0409";               /* LOCALE_ILANGUAGE */
    case 0x3: return "ENU";                /* LOCALE_SABBREVLANGNAME */
    case 0x7: return "USA";
    case 0x5: return "1";                  /* LOCALE_ICOUNTRY */
    case 0xB: return "437";                /* LOCALE_IDEFAULTCODEPAGE */
    case 0x1004: return "1252";            /* LOCALE_IDEFAULTANSICODEPAGE */
    case 0x59: return "en";                /* LOCALE_SISO639LANGNAME */
    case 0x5A: return "US";                /* LOCALE_SISO3166CTRYNAME */
    case 0x1001: return "English";
    case 0x1002: return "United States";
    case 0xE: return ".";
    case 0xF: return ",";
    case 0x1F: return "M/d/yyyy";
    case 0x20: return "dddd, MMMM dd, yyyy";
    case 0x1003: return "h:mm:ss tt";
    default: return "";
    }
}
SHIM(GetLocaleInfoA) {
    const char *s = locale_info(ARG(1));
    uint32_t n = (uint32_t)strlen(s) + 1;
    if (ARG(3)) { if (ARG(3) < n) RET(0, 4); memcpy(MEM + ARG(2), s, n); }
    RET(n, 4);
}
SHIM(GetLocaleInfoW) {
    const char *s = locale_info(ARG(1));
    uint32_t n = (uint32_t)strlen(s) + 1;
    if (ARG(3)) {
        if (ARG(3) < n) RET(0, 4);
        for (uint32_t i = 0; i < n; i++) M16(ARG(2) + 2 * i) = (uint8_t)s[i];
    }
    RET(n, 4);
}
SHIM(GetStringTypeA) {
    /* (lcid, type, src, n, out) */
    uint32_t src = ARG(2), out = ARG(4);
    int32_t n = (int32_t)ARG(3);
    if (n < 0) n = (int32_t)strlen(GSTR(src)) + 1;
    for (int32_t i = 0; i < n; i++) {
        uint8_t ch = M8(src + i);
        uint16_t t = 0;
        if (ch >= 'A' && ch <= 'Z') t |= 0x101;
        if (ch >= 'a' && ch <= 'z') t |= 0x102;
        if (ch >= '0' && ch <= '9') t |= 0x084;
        if (ch == ' ' || (ch >= 9 && ch <= 13)) t |= 0x008;
        if (ch == ' ') t |= 0x040;
        if (ch < 32 || ch == 127) t |= 0x020;
        if (ch > 32 && ch < 127 && !(t & 0x107)) t |= 0x010;
        M16(out + 2 * i) = t;
    }
    RET(1, 5);
}
SHIM(GetStringTypeW) {
    /* (type, src, n, out) */
    uint32_t src = ARG(1), out = ARG(3);
    int32_t n = (int32_t)ARG(2);
    if (n < 0) { n = 0; while (M16(src + 2 * n)) n++; n++; }
    for (int32_t i = 0; i < n; i++) {
        uint16_t ch = M16(src + 2 * i);
        uint16_t t = 0;
        if (ch >= 'A' && ch <= 'Z') t |= 0x101;
        if (ch >= 'a' && ch <= 'z') t |= 0x102;
        if (ch >= '0' && ch <= '9') t |= 0x084;
        if (ch == ' ' || (ch >= 9 && ch <= 13)) t |= 0x008;
        if (ch == ' ') t |= 0x040;
        if (ch < 32 || ch == 127) t |= 0x020;
        if (ch > 32 && ch < 127 && !(t & 0x107)) t |= 0x010;
        M16(out + 2 * i) = t;
    }
    RET(1, 4);
}
SHIM(LCMapStringA) {
    /* (lcid, flags, src, n, dst, cap) */
    uint32_t fl = ARG(1), src = ARG(2), dst = ARG(4), cap = ARG(5);
    int32_t n = (int32_t)ARG(3);
    if (n < 0) n = (int32_t)strlen(GSTR(src)) + 1;
    if (!cap) RET(n, 6);
    for (int32_t i = 0; i < n && i < (int32_t)cap; i++) {
        uint8_t ch = M8(src + i);
        if (fl & 0x100) ch = (uint8_t)tolower(ch);
        if (fl & 0x200) ch = (uint8_t)toupper(ch);
        M8(dst + i) = ch;
    }
    RET(n, 6);
}
SHIM(LCMapStringW) {
    uint32_t fl = ARG(1), src = ARG(2), dst = ARG(4), cap = ARG(5);
    int32_t n = (int32_t)ARG(3);
    if (n < 0) { n = 0; while (M16(src + 2 * n)) n++; n++; }
    if (!cap) RET(n, 6);
    for (int32_t i = 0; i < n && i < (int32_t)cap; i++) {
        uint16_t ch = M16(src + 2 * i);
        if (ch < 128 && (fl & 0x100)) ch = (uint16_t)tolower(ch);
        if (ch < 128 && (fl & 0x200)) ch = (uint16_t)toupper(ch);
        M16(dst + 2 * i) = ch;
    }
    RET(n, 6);
}
SHIM(CompareStringA) {
    uint32_t fl = ARG(1);
    int32_t n1 = (int32_t)ARG(3), n2 = (int32_t)ARG(5);
    const char *a = GSTR(ARG(2)), *b = GSTR(ARG(4));
    if (n1 < 0) n1 = (int32_t)strlen(a);
    if (n2 < 0) n2 = (int32_t)strlen(b);
    int32_t m = n1 < n2 ? n1 : n2;
    int r = (fl & 1) ? strncasecmp(a, b, (size_t)m) : strncmp(a, b, (size_t)m);
    if (!r) r = n1 - n2;
    RET(r < 0 ? 1 : r > 0 ? 3 : 2, 6);
}
SHIM(CompareStringW) {
    uint32_t fl = ARG(1), a = ARG(2), b = ARG(4);
    int32_t n1 = (int32_t)ARG(3), n2 = (int32_t)ARG(5);
    if (n1 < 0) { n1 = 0; while (M16(a + 2 * n1)) n1++; }
    if (n2 < 0) { n2 = 0; while (M16(b + 2 * n2)) n2++; }
    int r = 0;
    for (int32_t i = 0; i < n1 && i < n2 && !r; i++) {
        int x = M16(a + 2 * i), y = M16(b + 2 * i);
        if (fl & 1) { x = x < 128 ? tolower(x) : x; y = y < 128 ? tolower(y) : y; }
        r = x - y;
    }
    if (!r) r = n1 - n2;
    RET(r < 0 ? 1 : r > 0 ? 3 : 2, 6);
}
SHIM(GetDateFormatA) {
    const char *s = "1/1/2008";
    uint32_t n = (uint32_t)strlen(s) + 1;
    if (ARG(5)) snprintf((char *)MEM + ARG(4), ARG(5), "%s", s);
    RET(n, 6);
}
SHIM(GetTimeFormatA) {
    const char *s = "12:00:00 PM";
    uint32_t n = (uint32_t)strlen(s) + 1;
    if (ARG(5)) snprintf((char *)MEM + ARG(4), ARG(5), "%s", s);
    RET(n, 6);
}

/* ===================== loaded modules ===================== */
#define MAX_MODS 16
static struct { char name[64]; uint32_t base; } g_mods[MAX_MODS];
static int g_nmods;
void rt_module_add(const char *name, uint32_t base) {
    if (g_nmods < MAX_MODS) {
        snprintf(g_mods[g_nmods].name, sizeof g_mods[0].name, "%s", name);
        g_mods[g_nmods++].base = base;
    }
}
/* Matches "d3dx9_35", "d3dx9_35.dll" or a path ending in either. */
static uint32_t module_base(const char *n) {
    if (!n) return 0;
    const char *s = strrchr(n, '\\');
    s = s ? s + 1 : n;
    for (int i = 0; i < g_nmods; i++) {
        size_t l = strlen(s);
        if (!strcasecmp(g_mods[i].name, s)) return g_mods[i].base;
        if (!strncasecmp(g_mods[i].name, s, l) && !strcasecmp(g_mods[i].name + l, ".dll")) return g_mods[i].base;
    }
    return 0;
}
static const char *module_name_of(uint32_t base) {
    for (int i = 0; i < g_nmods; i++)
        if (g_mods[i].base == base) return g_mods[i].name;
    return NULL;
}

/* ===================== resources ===================== */
/* id is either an integer (<0x10000) or a guest string (wide if `wide`). */
static int res_name_eq(uint32_t rsrc, uint32_t ent, uint32_t id, int wide) {
    uint32_t nm = M32(ent);
    if (id < 0x10000) return !(nm & 0x80000000u) && (nm & 0xFFFF) == id;
    char want[128];
    int i = 0;
    for (; i < 127; i++) {
        uint32_t ch = wide ? M16(id + 2 * i) : M8(id + i);
        if (!ch) break;
        want[i] = (char)ch;
    }
    want[i] = 0;
    if (want[0] == '#') return !(nm & 0x80000000u) && (nm & 0xFFFF) == (uint32_t)atoi(want + 1);
    if (!(nm & 0x80000000u)) return 0;
    uint32_t s = rsrc + (nm & 0x7FFFFFFF);
    uint16_t len = M16(s);
    if (len != strlen(want)) return 0;
    for (int k = 0; k < len; k++)
        if (toupper(M16(s + 2 + 2 * k)) != toupper((uint8_t)want[k])) return 0;
    return 1;
}
static uint32_t res_find_in(uint32_t rsrc, uint32_t dir, uint32_t id, int wide) {
    uint32_t n = M16(dir + 12) + M16(dir + 14);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t ent = dir + 16 + 8 * i;
        if (id == 0xFFFFFFFFu || res_name_eq(rsrc, ent, id, wide)) return M32(ent + 4);
    }
    return 0xFFFFFFFFu;
}
static uint32_t find_resource(uint32_t hmod, uint32_t name, uint32_t type, int wide) {
    uint32_t base = hmod && hmod >= 0x10000 && module_name_of(hmod) ? hmod : GUEST_IMAGE_BASE;
    uint32_t pe = base + M32(base + 0x3C);
    uint32_t rva = M32(pe + 24 + 112);
    if (!rva) return 0;
    uint32_t rsrc = base + rva;
    uint32_t e = res_find_in(rsrc, rsrc, type, wide);
    if (e == 0xFFFFFFFFu || !(e & 0x80000000u)) return 0;
    e = res_find_in(rsrc, rsrc + (e & 0x7FFFFFFF), name, wide);
    if (e == 0xFFFFFFFFu || !(e & 0x80000000u)) return 0;
    e = res_find_in(rsrc, rsrc + (e & 0x7FFFFFFF), 0xFFFFFFFFu, wide); /* first language */
    if (e == 0xFFFFFFFFu || (e & 0x80000000u)) return 0;
    return rsrc + e; /* IMAGE_RESOURCE_DATA_ENTRY */
}
SHIM(FindResourceA) {
    uint32_t r = find_resource(ARG(0), ARG(1), ARG(2), 0);
    if (!r) rt_set_last_error(c, 1814);
    RET(r, 3);
}
SHIM(FindResourceW) {
    uint32_t r = find_resource(ARG(0), ARG(1), ARG(2), 1);
    if (!r) rt_set_last_error(c, 1814);
    RET(r, 3);
}
SHIM(LoadResource) {
    uint32_t hmod = ARG(0), r = ARG(1);
    uint32_t base = hmod && module_name_of(hmod) ? hmod : GUEST_IMAGE_BASE;
    RET(r ? base + M32(r) : 0, 2);
}
SHIM(LockResource) { RET(ARG(0), 1); }
SHIM(SizeofResource) { RET(ARG(1) ? M32(ARG(1) + 4) : 0, 2); }
SHIM(FreeResource) { RET(0, 1); }

/* ===================== wide-path variants ===================== */
/* Narrows a guest UTF-16 string into a fresh guest buffer. */
static uint32_t narrow_dup(uint32_t w) {
    char buf[1024];
    int i = 0;
    for (; w && i < 1023 && M16(w + 2 * i); i++) buf[i] = (char)M16(w + 2 * i);
    buf[i] = 0;
    return gstrdup(buf);
}
/* Calls an A shim with its first `nstr` string args narrowed in place. */
static void call_narrowed(CPU *c, ShimFn fn, int nstr) {
    uint32_t tmp[2] = {0, 0};
    for (int i = 0; i < nstr; i++) { tmp[i] = narrow_dup(ARG(i)); ARG(i) = tmp[i]; }
    fn(c);
    for (int i = 0; i < nstr; i++) gfree(tmp[i]);
}
SHIM(CreateFileW) { call_narrowed(c, shim_CreateFileA, 1); }
SHIM(DeleteFileW) { call_narrowed(c, shim_DeleteFileA, 1); }
SHIM(MoveFileW) { call_narrowed(c, shim_MoveFileA, 2); }

/* ===================== file mapping ===================== */
typedef struct { int fd; uint64_t size; } GMapping;
SHIM(CreateFileMappingA) {
    GFile *f = h_get(ARG(0), H_FILE);
    struct stat st;
    if (!f || fstat(f->fd, &st)) RET(0, 6);
    GMapping *m = calloc(1, sizeof *m);
    m->fd = f->fd;
    m->size = ARG(3) || ARG(4) ? ((uint64_t)ARG(3) << 32 | ARG(4)) : (uint64_t)st.st_size;
    RET(h_new(H_OTHER, m), 6);
}
SHIM(MapViewOfFile) {
    GMapping *m = h_get(ARG(0), H_OTHER);
    if (!m) RET(0, 5);
    uint64_t off = (uint64_t)ARG(2) << 32 | ARG(3);
    uint32_t n = ARG(4) ? ARG(4) : (uint32_t)(m->size - off);
    if (ARG(1) & 2) LOG("MapViewOfFile: writable view is a private copy");
    uint32_t p = gvalloc(0, n ? n : 1);
    if (!p) RET(0, 5);
    ssize_t r = pread(m->fd, MEM + p, n, (off_t)off);
    (void)r;
    RET(p, 5);
}
SHIM(UnmapViewOfFile) { gvfree(ARG(0)); RET(1, 1); }
SHIM(GetFileSizeEx) {
    GFile *f = h_get(ARG(0), H_FILE);
    struct stat st;
    if (!f || fstat(f->fd, &st)) RET(0, 2);
    M32(ARG(1)) = (uint32_t)st.st_size;
    M32(ARG(1) + 4) = (uint32_t)((uint64_t)st.st_size >> 32);
    RET(1, 2);
}
SHIM(GetFullPathNameA) {
    const char *in = GSTR(ARG(0));
    uint32_t n = ARG(1), out = ARG(2), fp = ARG(3);
    char full[1024];
    if (in[0] && in[1] == ':') snprintf(full, sizeof full, "%s", in);
    else if (in[0] == '\\') snprintf(full, sizeof full, "C:%s", in);
    else snprintf(full, sizeof full, GAME_WIN_DIR "\\%s", in);
    for (char *q = full; *q; q++) if (*q == '/') *q = '\\';
    uint32_t len = (uint32_t)strlen(full);
    if (len + 1 > n) RET(len + 1, 4);
    memcpy(MEM + out, full, len + 1);
    if (fp) { char *s = strrchr(full, '\\'); M32(fp) = out + (uint32_t)(s ? s + 1 - full : 0); }
    RET(len, 4);
}
SHIM(GetTempPathA) {
    const char *p = "C:\\Users\\Player\\Temp\\";
    uint32_t len = (uint32_t)strlen(p);
    if (ARG(0) > len) memcpy(MEM + ARG(1), p, len + 1);
    RET(len, 2);
}
static uint32_t g_tmpctr = 1;
SHIM(GetTempFileNameA) {
    uint32_t u = ARG(2) ? ARG(2) : __atomic_fetch_add(&g_tmpctr, 1, __ATOMIC_SEQ_CST);
    char name[1024];
    snprintf(name, sizeof name, "%s%s%.3s%04X.tmp", GSTR(ARG(0)),
             GSTR(ARG(0))[0] && GSTR(ARG(0))[strlen(GSTR(ARG(0))) - 1] != '\\' ? "\\" : "", GSTR(ARG(1)), u & 0xFFFF);
    strcpy((char *)MEM + ARG(3), name);
    if (!ARG(2)) {
        char host[1024];
        rt_host_path(name, host, sizeof host);
        mkdirs_for(host);
        int fd = open(host, O_CREAT | O_WRONLY, 0644);
        if (fd >= 0) close(fd);
    }
    RET(u, 4);
}
SHIM(GetTempFileNameW) {
    uint32_t a = narrow_dup(ARG(0)), b = narrow_dup(ARG(1)), out = ARG(3);
    uint32_t tmp = gmalloc(1024);
    ARG(0) = a; ARG(1) = b; ARG(3) = tmp;
    shim_GetTempFileNameA(c);
    int i = 0;
    do M16(out + 2 * i) = M8(tmp + i); while (M8(tmp + i++));
    gfree(a); gfree(b); gfree(tmp);
}

/* ===================== misc ===================== */
SHIM(FormatMessageA) {
    uint32_t flags = ARG(0), id = ARG(2), buf = ARG(4), n = ARG(5);
    char msg[64];
    int len = snprintf(msg, sizeof msg, "Error %u.\r\n", id);
    if (flags & 0x100) {
        uint32_t p = gmalloc((uint32_t)len + 1);
        memcpy(MEM + p, msg, len + 1);
        M32(buf) = p;
    } else {
        if ((uint32_t)len + 1 > n) RET(0, 7);
        memcpy(MEM + buf, msg, len + 1);
    }
    RET(len, 7);
}
SHIM(LocalFree) { if (ARG(0)) gfree(ARG(0)); RET(0, 1); }
SHIM(InterlockedCompareExchange) {
    uint32_t exp = ARG(2);
    __atomic_compare_exchange_n((uint32_t *)(MEM + ARG(0)), &exp, ARG(1), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    RET(exp, 3);
}
SHIM(lstrcmpiA) { RET((uint32_t)strcasecmp(GSTR(ARG(0)) ? GSTR(ARG(0)) : "", GSTR(ARG(1)) ? GSTR(ARG(1)) : ""), 2); }
SHIM(IsDBCSLeadByte) { RET(0, 1); }
SHIM(IsProcessorFeaturePresent) {
    uint32_t f = ARG(0);
    RET(f == 3 || f == 6 || f == 10, 1); /* MMX, SSE, SSE2 (matches rt_cpuid) */
}
SHIM(GetVersion) { RET(0x0A280105u, 0); } /* XP, build 2600 */
SHIM(GetSystemInfo) {
    uint32_t p = ARG(0);
    memset(MEM + p, 0, 36);
    M32(p + 4) = 0x1000;
    M32(p + 8) = 0x10000;
    M32(p + 12) = 0x7FFEFFFF;
    M32(p + 16) = (1u << guest_cpus()) - 1;  /* active processor mask */
    M32(p + 20) = guest_cpus();               /* number of processors */
    M32(p + 24) = 586;
    M32(p + 28) = 0x10000;
    M16(p + 32) = 6;
    RET(0, 1);
}
SHIM(GlobalMemoryStatus) {
    uint32_t p = ARG(0);
    M32(p) = 32;
    M32(p + 4) = 30;
    M32(p + 8) = 0x40000000u;  /* 1 GB physical */
    M32(p + 12) = 0x30000000u;
    M32(p + 16) = 0x80000000u;
    M32(p + 20) = 0x70000000u;
    M32(p + 24) = 0x7FFE0000u;
    M32(p + 28) = 0x60000000u;
    RET(0, 1);
}
SHIM(DisableThreadLibraryCalls) { RET(1, 1); }
SHIM(LocalAlloc) {
    uint32_t p = gmalloc(ARG(1) ? ARG(1) : 1);
    if (p && (ARG(0) & 0x40)) memset(MEM + p, 0, ARG(1));
    RET(p, 2);
}
static uint32_t put_dir(uint32_t buf, uint32_t n, const char *s) {
    uint32_t len = (uint32_t)strlen(s);
    if (len + 1 > n) return len + 1;
    memcpy(MEM + buf, s, len + 1);
    return len;
}
SHIM(GetWindowsDirectoryA) { RET(put_dir(ARG(0), ARG(1), "C:\\WINDOWS"), 2); }
SHIM(GetSystemDirectoryA) { RET(put_dir(ARG(0), ARG(1), "C:\\WINDOWS\\system32"), 2); }
SHIM(SetErrorMode) { RET(0, 1); }
SHIM(IsBadReadPtr) { RET(ARG(0) < 0x10000, 2); }
SHIM(IsBadWritePtr) { RET(ARG(0) < 0x10000, 2); }
SHIM(IsBadCodePtr) { RET(ARG(0) < 0x10000, 1); }


/* ===================== added for LEGO Marvel ===================== */
SHIM(GetFullPathNameW) {
    uint32_t in = narrow_dup(ARG(0)), n = ARG(1), out = ARG(2), fp = ARG(3);
    uint32_t tmp = gmalloc(1024);
    ARG(0) = in; ARG(1) = 1024; ARG(2) = tmp; ARG(3) = 0;
    uint32_t esp0 = c->r[4];
    shim_GetFullPathNameA(c);
    c->r[4] = esp0;
    uint32_t len = c->r[0];
    if (len && len + 1 <= n) {
        for (uint32_t i = 0; i <= len; i++) M16(out + 2 * i) = M8(tmp + i);
        if (fp) {
            uint32_t last = 0;
            for (uint32_t i = 0; i < len; i++) if (M8(tmp + i) == '\\') last = i + 1;
            M32(fp) = out + 2 * last;
        }
    } else if (len) len++;
    gfree(tmp);
    gfree(in);
    RET(len, 4);
}

SHIM(TryEnterCriticalSection) {
    uint32_t cs = ARG(0);
    uint32_t tid = M32(TEB(c) + 0x24);
    if (__atomic_load_n((uint32_t *)(MEM + cs + 0xCu), __ATOMIC_RELAXED) == tid) {
        M32(cs + 8)++;
        RET(1, 1);
    }
    uint32_t exp = 0u;
    if (__atomic_compare_exchange_n((uint32_t *)(MEM + cs), &exp, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        M32(cs + 8) = 1u;
        __atomic_store_n((uint32_t *)(MEM + cs + 0xCu), tid, __ATOMIC_RELAXED);
        RET(1, 1);
    }
    RET(0, 1);
}
SHIM(InitializeCriticalSectionAndSpinCount) {
    memset(MEM + ARG(0), 0, 24);
    M32(ARG(0) + 4) = ARG(1);
    RET(1, 2);
}
SHIM(GetModuleFileNameW) {
    const char *p = GAME_WIN_DIR "\\" GAME_EXE;
    uint32_t n = ARG(2), o = ARG(1), i = 0;
    for (; p[i] && i + 1 < n; i++) M16(o + 2 * i) = (uint8_t)p[i];
    if (n) M16(o + 2 * i) = 0;
    RET(i, 3);
}
SHIM(GetModuleHandleW) {
    if (!ARG(0)) RET(GUEST_IMAGE_BASE, 1);
    call_narrowed(c, shim_GetModuleHandleA, 1);
}
SHIM(GetStartupInfoW) {
    memset(MEM + ARG(0), 0, 68);
    M32(ARG(0)) = 68;
    RET(0, 1);
}
SHIM(HeapSetInformation) { RET(1, 4); }
/* Pointer encoding is an identity here: nothing outside the guest decodes. */
SHIM(EncodePointer) { RET(ARG(0), 1); }
SHIM(DecodePointer) { RET(ARG(0), 1); }
SHIM(GetFileInformationByHandle) {
    GFile *f = h_get(ARG(0), H_FILE);
    struct stat st;
    if (!f || fstat(f->fd, &st)) RET(0, 2);
    uint32_t o = ARG(1);
    memset(MEM + o, 0, 52);
    M32(o) = attrs_of(&st);
    uint64_t ft = ((uint64_t)st.st_mtime + 11644473600ull) * 10000000ull;
    for (int k = 0; k < 3; k++) { M32(o + 4 + 8 * k) = (uint32_t)ft; M32(o + 8 + 8 * k) = (uint32_t)(ft >> 32); }
    M32(o + 28) = 0x4C454731u;  /* volume serial */
    M32(o + 32) = (uint32_t)((uint64_t)st.st_size >> 32);
    M32(o + 36) = (uint32_t)st.st_size;
    M32(o + 40) = 1;
    M32(o + 44) = (uint32_t)((uint64_t)st.st_ino >> 32);
    M32(o + 48) = (uint32_t)st.st_ino;
    RET(1, 2);
}
SHIM(CreatePipe) { rt_set_last_error(c, 5); RET(0, 4); }
SHIM(CreateProcessA) {
    LOG("CreateProcessA(%s, %s) refused", GSTR(ARG(0)) ? GSTR(ARG(0)) : "", GSTR(ARG(1)) ? GSTR(ARG(1)) : "");
    rt_set_last_error(c, 5);
    RET(0, 10);
}
SHIM(GetExitCodeProcess) { M32(ARG(1)) = 1; RET(1, 2); }
SHIM(SetFileAttributesA) { RET(1, 2); }
SHIM(RemoveDirectoryA) {
    char host[1024];
    rt_host_path(GSTR(ARG(0)), host, sizeof host);
    RET(rmdir(host) == 0, 1);
}
SHIM(SetFileTime) { RET(1, 4); }
SHIM(ExitThread) {
    LOG("ExitThread(%u)", ARG(0));
    GThread *t = t_gthread;
    if (!t) { fflush(NULL); _exit((int)ARG(0)); }
    t->exit_code = ARG(0);
    thread_exit_slot(c);
    w_signal(&t->w);
    pthread_exit(NULL);
}
static void put_systemtime(uint32_t o, uint64_t ft) {
    time_t t = (time_t)(ft / 10000000ull - 11644473600ull);
    struct tm tm;
    gmtime_r(&t, &tm);
    M16(o) = (uint16_t)(tm.tm_year + 1900);
    M16(o + 2) = (uint16_t)(tm.tm_mon + 1);
    M16(o + 4) = (uint16_t)tm.tm_wday;
    M16(o + 6) = (uint16_t)tm.tm_mday;
    M16(o + 8) = (uint16_t)tm.tm_hour;
    M16(o + 10) = (uint16_t)tm.tm_min;
    M16(o + 12) = (uint16_t)tm.tm_sec;
    M16(o + 14) = (uint16_t)((ft / 10000) % 1000);
}
SHIM(GetSystemTime) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    put_systemtime(ARG(0), ((uint64_t)tv.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)tv.tv_usec * 10);
    RET(0, 1);
}
SHIM(SystemTimeToFileTime) {
    uint32_t i = ARG(0);
    struct tm tm = {0};
    tm.tm_year = M16(i) - 1900;
    tm.tm_mon = M16(i + 2) - 1;
    tm.tm_mday = M16(i + 6);
    tm.tm_hour = M16(i + 8);
    tm.tm_min = M16(i + 10);
    tm.tm_sec = M16(i + 12);
    uint64_t ft = ((uint64_t)timegm(&tm) + 11644473600ull) * 10000000ull + (uint64_t)M16(i + 14) * 10000;
    M32(ARG(1)) = (uint32_t)ft;
    M32(ARG(1) + 4) = (uint32_t)(ft >> 32);
    RET(1, 2);
}
SHIM(CopyFileA) {
    char a[1024], b[1024];
    rt_host_path(GSTR(ARG(0)), a, sizeof a);
    rt_host_path(GSTR(ARG(1)), b, sizeof b);
    if (ARG(2) && access(b, F_OK) == 0) RET(0, 3);
    int in = open(a, O_RDONLY);
    if (in < 0) RET(0, 3);
    mkdirs_for(b);
    int out = open(b, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { close(in); RET(0, 3); }
    char buf[65536];
    ssize_t n;
    while ((n = read(in, buf, sizeof buf)) > 0) if (write(out, buf, (size_t)n) != n) break;
    close(in);
    close(out);
    RET(n == 0, 3);
}

static const ShimDef k32[] = {
#define S(n) {"KERNEL32.dll", #n, shim_##n},
    S(TryEnterCriticalSection) S(InitializeCriticalSectionAndSpinCount) S(GetModuleFileNameW)
    S(GetModuleHandleW) S(GetStartupInfoW) S(HeapSetInformation) S(EncodePointer) S(DecodePointer)
    S(GetFileInformationByHandle) S(CreatePipe) S(CreateProcessA) S(GetExitCodeProcess)
    S(SetFileAttributesA) S(RemoveDirectoryA) S(SetFileTime) S(ExitThread) S(GetSystemTime)
    S(SystemTimeToFileTime) S(CopyFileA) S(GetFullPathNameW)
    S(ReadFileEx) S(WriteFileEx) S(SleepEx) S(CreateThread) S(ResumeThread) S(GetExitCodeThread) S(GetCurrentThreadId) S(GetCurrentProcessId)
    S(GetCurrentThread) S(GetCurrentProcess) S(SetThreadPriority) S(SetThreadAffinityMask)
    S(SetProcessAffinityMask) S(GetProcessAffinityMask) S(SetThreadExecutionState) S(Sleep)
    S(TlsAlloc) S(TlsFree) S(TlsGetValue) S(TlsSetValue)
    S(InitializeCriticalSection) S(DeleteCriticalSection) S(EnterCriticalSection) S(LeaveCriticalSection)
    S(CreateEventA) S(SetEvent) S(ResetEvent) S(CreateMutexA) S(ReleaseMutex) S(CreateSemaphoreA)
    S(ReleaseSemaphore) S(WaitForSingleObject) S(WaitForMultipleObjects) S(WaitForMultipleObjectsEx)
    S(CreateFileA) S(ReadFile) S(WriteFile) S(SetFilePointer) S(SetFilePointerEx) S(GetFileSize)
    S(GetFileType) S(FlushFileBuffers) S(SetEndOfFile) S(CloseHandle) S(GetFileAttributesA)
    S(GetFileAttributesExA) S(DeleteFileA) S(MoveFileA) S(CreateDirectoryA) S(FindFirstFileA)
    S(FindNextFileA) S(FindClose)
    S(GetProcessHeap) S(HeapCreate) S(HeapDestroy) S(HeapAlloc) S(HeapFree) S(HeapSize) S(HeapReAlloc)
    S(VirtualAlloc) S(VirtualFree)
    S(InterlockedIncrement) S(InterlockedDecrement) S(InterlockedExchange)
    S(GetTickCount) S(QueryPerformanceCounter) S(QueryPerformanceFrequency) S(GetSystemTimeAsFileTime)
    S(FileTimeToLocalFileTime) S(FileTimeToSystemTime) S(GetTimeZoneInformation)
    S(GetCommandLineA) S(GetEnvironmentStrings) S(GetEnvironmentStringsW) S(FreeEnvironmentStringsA)
    S(FreeEnvironmentStringsW) S(SetEnvironmentVariableA) S(ExpandEnvironmentStringsA) S(GetStartupInfoA)
    S(GetStdHandle) S(SetStdHandle) S(SetHandleCount) S(GetVersionExA) S(VerifyVersionInfoA)
    S(VerSetConditionMask) S(IsDebuggerPresent) S(GetLastError) S(SetLastError)
    S(SetUnhandledExceptionFilter) S(UnhandledExceptionFilter) S(SetConsoleCtrlHandler)
    S(OutputDebugStringA) S(OutputDebugStringW) S(DebugBreak) S(FatalAppExitA) S(ExitProcess)
    S(TerminateProcess) S(RaiseException) S(RtlUnwind)
    S(GetModuleHandleA) S(LoadLibraryA) S(LoadLibraryW) S(FreeLibrary) S(GetProcAddress) S(GetModuleFileNameA)
    S(GetConsoleCP) S(GetConsoleOutputCP) S(GetConsoleMode) S(WriteConsoleA) S(WriteConsoleW)
    S(GetACP) S(GetOEMCP) S(IsValidCodePage) S(GetCPInfo) S(MultiByteToWideChar) S(WideCharToMultiByte)
    S(GetUserDefaultLCID) S(GetUserDefaultLangID) S(GetUserGeoID) S(IsValidLocale) S(EnumSystemLocalesA)
    S(GetLocaleInfoA) S(GetLocaleInfoW) S(GetStringTypeA) S(GetStringTypeW) S(LCMapStringA) S(LCMapStringW)
    S(CompareStringA) S(CompareStringW) S(GetDateFormatA) S(GetTimeFormatA)
    S(FindResourceA) S(FindResourceW) S(LoadResource) S(LockResource) S(SizeofResource) S(FreeResource) S(CreateFileW) S(DeleteFileW) S(MoveFileW) S(CreateFileMappingA) S(MapViewOfFile) S(UnmapViewOfFile) S(GetFileSizeEx) S(GetFullPathNameA) S(GetTempPathA) S(GetTempFileNameA) S(GetTempFileNameW) S(FormatMessageA) S(LocalFree) S(InterlockedCompareExchange) S(lstrcmpiA) S(IsDBCSLeadByte) S(IsProcessorFeaturePresent) S(GetVersion) S(GetSystemInfo) S(GlobalMemoryStatus) S(DisableThreadLibraryCalls) S(LocalAlloc) S(GetWindowsDirectoryA) S(GetSystemDirectoryA) S(SetErrorMode) S(IsBadReadPtr) S(IsBadWritePtr) S(IsBadCodePtr)
#undef S
    {NULL, NULL, NULL}
};

void k32_init(void) {
    rt_register_shims(k32);
    /* command line, environment, PEB */
    uint32_t m = GUEST_MISC_BASE;
    memset(MEM + m, 0, 0x10000);
    M32(m + 8) = GUEST_IMAGE_BASE;          /* PEB.ImageBaseAddress */
    g_cmdline = m + 0x1000;
    strcpy((char *)MEM + g_cmdline, "\"" GAME_WIN_DIR "\\" GAME_EXE "\"");
    g_env = m + 0x1100;                     /* "A=B\0\0" */
    strcpy((char *)MEM + g_env, "OS=Windows_NT");
    g_envw = m + 0x1200;
    const char *e = "OS=Windows_NT";
    for (int i = 0; e[i]; i++) M16(g_envw + 2 * i) = (uint8_t)e[i];
}

void k32_set_event(uint32_t h) {
    Waitable *w = h_get(h, H_EVENT);
    if (w) w_signal(w);
}
