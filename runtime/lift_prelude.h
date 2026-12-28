/* Included by generated files only. */
#pragma once
#include <setjmp.h>
#include "rt_table.h"

/* Indirect call through a 2-entry polymorphic per-site cache (see dispatch.c). */
void rt_call_ic(CPU *c, uint32_t t, const FnEntry **cache);
void rt_call_ic2(CPU *c, uint32_t t, const FnEntry **c0, const FnEntry **c1);
jmp_buf *rt_setjmp_slot(CPU *c, uint32_t guest_jb);
void rt_setjmp3(CPU *c);
__attribute__((cold)) void rt_cs_enter_slow(CPU *c, uint32_t cs);
__attribute__((cold)) void rt_cs_leave_slow(uint32_t cs);

static inline uint8_t *rt_mem_base(void) { return MEM; }

#if defined(__aarch64__)
static inline uint64_t rt_cntvct_inline(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}
static inline uint32_t rt_tick_ms(void) {
    static uint64_t s_frq;
    if (__builtin_expect(!s_frq, 0))
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(s_frq));
    return (uint32_t)((rt_cntvct_inline() * 1000ull) / s_frq);
}
#else
static inline uint64_t rt_cntvct_inline(void) { return rt_rdtsc(); }
static inline uint32_t rt_tick_ms(void) { return (uint32_t)(rt_rdtsc() / 1000000ull); }
#endif

static inline void rt_movsd(uint8_t * restrict mem_, uint32_t n, uint32_t dst, uint32_t src) {
    /* forward rep movsd; overlapping copies must behave like the dword loop */
    if (!n) return;
    if (dst <= src || dst >= src + n * 4) memmove(mem_ + dst, mem_ + src, (size_t)n * 4);
    else for (uint32_t k = 0; k < n; k++) *(u32u *)(mem_ + dst + 4 * k) = *(u32u *)(mem_ + src + 4 * k);
}
static inline void rt_movsb(uint8_t * restrict mem_, uint32_t n, uint32_t dst, uint32_t src) {
    if (!n) return;
    if (dst <= src || dst >= src + n) memmove(mem_ + dst, mem_ + src, (size_t)n);
    else for (uint32_t k = 0; k < n; k++) mem_[dst + k] = mem_[src + k];
}
static inline void rt_stosd(uint8_t * restrict mem_, uint32_t n, uint32_t dst, uint32_t val) {
    if (!n) return;
    if (!val) { memset(mem_ + dst, 0, (size_t)n * 4); return; }
    for (uint32_t k = 0; k < n; k++) *(u32u *)(mem_ + dst + 4 * k) = val;
}

#pragma GCC diagnostic ignored "-Wunused-label"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"

#if defined(__aarch64__) && defined(LB_REG_ABI)
/* Fixed-register ARM64 guest ABI:
 * - x20..x28 carry (c, MEM, eax..esi) across lifted function boundaries (0 memory spills!).
 * - Inside each function body, eax..esi are ordinary SSA locals so LLVM unlocks full
 *   SSA optimization (LICM/GVN/CSE/vectorization) and never hits reserved-register bugs.
 * - Out-of-line AAPCS64 trampolines (reg_abi_arm64.S) handle host/thunk/IC-miss spills,
 *   cutting CALL_IC2 and tail-dispatch code size by ~15 MB across libmain.so. */
register CPU     *g_c   asm("x20");
register uint8_t *g_mem asm("x21");
register uint32_t g_eax asm("w22");
register uint32_t g_ecx asm("w23");
register uint32_t g_edx asm("w24");
register uint32_t g_ebx asm("w25");
register uint32_t g_esp asm("w26");
register uint32_t g_ebp asm("w27");
register uint32_t g_esi asm("w28");

typedef void (*LiftedFn)(void) __attribute__((preserve_none));

void rt_call_bridge(uint32_t target);
void rt_thunk_bridge(GuestFn fn);
void rt_ic2_miss_bridge(uint32_t target, const FnEntry **c0, const FnEntry **c1);

#ifndef LIFT_FN
#define LIFT_FN  __attribute__((preserve_none))
#define LIFT_SIG (void)
#define LIFT_ARG
#endif

#define RT_CALL_BRIDGE(t_) rt_call_bridge((t_))

#define LIFT_PROLOGUE_NOEDI() \
    CPU * const c = g_c; uint8_t * const mem_ = g_mem; \
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx, ebx = g_ebx, \
             esp = g_esp, ebp = g_ebp, esi = g_esi; \
    Flags f = {0}; uint32_t jt_ = 0; (void)c; (void)mem_; (void)f; (void)jt_
#define LIFT_PROLOGUE_EDI() \
    LIFT_PROLOGUE_NOEDI(); uint32_t edi = c->r[7]

#define SPILL_D_NOEDI() do { \
    g_eax = eax; g_ecx = ecx; g_edx = edx; g_ebx = ebx; \
    g_esp = esp; g_ebp = ebp; g_esi = esi; } while (0)
#define RELOAD_D_NOEDI() do { \
    eax = g_eax; ecx = g_ecx; edx = g_edx; ebx = g_ebx; \
    esp = g_esp; ebp = g_ebp; esi = g_esi; } while (0)
#define SPILL_D_EDI()  do { SPILL_D_NOEDI();  c->r[7] = edi; } while (0)
#define RELOAD_D_EDI() do { RELOAD_D_NOEDI(); edi = c->r[7]; } while (0)

#define SPILL_H_NOEDI() do { \
    c->r[0] = eax; c->r[1] = ecx; c->r[2] = edx; c->r[3] = ebx; \
    c->r[4] = esp; c->r[5] = ebp; c->r[6] = esi; } while (0)
#define RELOAD_H_NOEDI() do { \
    eax = c->r[0]; ecx = c->r[1]; edx = c->r[2]; ebx = c->r[3]; \
    esp = c->r[4]; ebp = c->r[5]; esi = c->r[6]; } while (0)
#define SPILL_H_EDI()  do { SPILL_H_NOEDI();  c->r[7] = edi; } while (0)
#define RELOAD_H_EDI() do { RELOAD_H_NOEDI(); edi = c->r[7]; } while (0)

#define CALL_IC2_IMPL(t_, nxt_, sp_d, rl_d) do { \
    esp -= 4; M32(esp) = (nxt_); \
    sp_d; \
    static const FnEntry *ic0_, *ic1_; \
    const FnEntry *e_ = __atomic_load_n(&ic0_, __ATOMIC_RELAXED); \
    if (__builtin_expect(!e_ || e_->addr != (t_), 0)) { \
        const FnEntry *e1_ = __atomic_load_n(&ic1_, __ATOMIC_RELAXED); \
        e_ = (e1_ && e1_->addr == (t_)) ? e1_ : NULL; \
    } \
    if (__builtin_expect(e_ != NULL, 1)) { \
        if (__builtin_expect((t_) < 0xFF000000u, 1)) ((LiftedFn)(void *)e_->fn)(); \
        else rt_thunk_bridge(e_->fn); \
    } else { \
        rt_ic2_miss_bridge((t_), &ic0_, &ic1_); \
    } \
    rl_d; \
} while (0)

#define CALL_IC2_NOEDI(t_, nxt_) CALL_IC2_IMPL(t_, nxt_, SPILL_D_NOEDI(), RELOAD_D_NOEDI())
#define CALL_IC2_EDI(t_, nxt_)   CALL_IC2_IMPL(t_, nxt_, SPILL_D_EDI(),   RELOAD_D_EDI())

#else
#ifndef LIFT_FN
#define LIFT_FN
#define LIFT_SIG (CPU * restrict c)
#define LIFT_ARG c
#endif

#define RT_CALL_BRIDGE(t_) rt_call(c, (t_))

#define LIFT_PROLOGUE_NOEDI() \
    uint8_t * const mem_ = rt_mem_base(); \
    uint32_t eax = c->r[0], ecx = c->r[1], edx = c->r[2], ebx = c->r[3], \
             esp = c->r[4], ebp = c->r[5], esi = c->r[6], edi = c->r[7]; \
    Flags f = {0}; uint32_t jt_ = 0; (void)mem_; (void)f; (void)jt_; (void)edi
#define LIFT_PROLOGUE_EDI() LIFT_PROLOGUE_NOEDI()

#define SPILL_H_NOEDI() do { c->r[0] = eax; c->r[1] = ecx; c->r[2] = edx; c->r[3] = ebx; \
    c->r[4] = esp; c->r[5] = ebp; c->r[6] = esi; c->r[7] = edi; } while (0)
#define RELOAD_H_NOEDI() do { eax = c->r[0]; ecx = c->r[1]; edx = c->r[2]; ebx = c->r[3]; \
    esp = c->r[4]; ebp = c->r[5]; esi = c->r[6]; edi = c->r[7]; } while (0)
#define SPILL_H_EDI()    SPILL_H_NOEDI()
#define RELOAD_H_EDI()   RELOAD_H_NOEDI()
#define SPILL_D_NOEDI()  SPILL_H_NOEDI()
#define RELOAD_D_NOEDI() RELOAD_H_NOEDI()
#define SPILL_D_EDI()    SPILL_H_NOEDI()
#define RELOAD_D_EDI()   RELOAD_H_NOEDI()

#define CALL_IC2_IMPL(t_, nxt_, sp_h, rl_h) do { \
    esp -= 4; M32(esp) = (nxt_); sp_h; \
    static const FnEntry *ic0_, *ic1_; \
    const FnEntry *e_ = __atomic_load_n(&ic0_, __ATOMIC_RELAXED); \
    if (__builtin_expect(!e_ || e_->addr != (t_), 0)) { \
        const FnEntry *e1_ = __atomic_load_n(&ic1_, __ATOMIC_RELAXED); \
        e_ = (e1_ && e1_->addr == (t_)) ? e1_ : NULL; \
    } \
    if (__builtin_expect(e_ != NULL, 1)) e_->fn(c); \
    else rt_call_ic2(c, (t_), &ic0_, &ic1_); \
    rl_h; \
} while (0)
#define CALL_IC2_NOEDI(t_, nxt_) CALL_IC2_IMPL(t_, nxt_, SPILL_H_NOEDI(), RELOAD_H_NOEDI())
#define CALL_IC2_EDI(t_, nxt_)   CALL_IC2_IMPL(t_, nxt_, SPILL_H_EDI(),   RELOAD_H_EDI())
#endif

/* Use function-local/register `mem_` so Clang never reloads MEM after guest stores. */
#undef M8
#undef M16
#undef M32
#undef M64
#undef MF32
#undef MF64
#define M8(a)   (*(uint8_t *)(mem_ + (uint32_t)(a)))
#define M16(a)  (*(u16u *)(mem_ + (uint32_t)(a)))
#define M32(a)  (*(u32u *)(mem_ + (uint32_t)(a)))
#define M64(a)  (*(u64u *)(mem_ + (uint32_t)(a)))
#define MF32(a) (*(f32u *)(mem_ + (uint32_t)(a)))
#define MF64(a) (*(f64u *)(mem_ + (uint32_t)(a)))

#define LOOP_BARRIER() __asm__ volatile("" ::: "memory")
#if defined(__aarch64__)
#define PAUSE_HINT() __asm__ volatile("yield" ::: "memory")
#else
#define PAUSE_HINT() LOOP_BARRIER()
#endif

/* Memory ordering for multi-core ARM (see mem_order in tools/lift.py). */
#if defined(__aarch64__)
#define ST_FENCE() __asm__ volatile("dmb ishst" ::: "memory")
#define FULL_FENCE() __asm__ volatile("dmb ish" ::: "memory")
#define LD_FENCE() __asm__ volatile("dmb ishld" ::: "memory")
#else
#define ST_FENCE() ((void)0)
#define FULL_FENCE() ((void)0)
#define LD_FENCE() ((void)0)
#endif

/* Guest memory other threads can see (see TSO in tools/lift.py). */
#if defined(__aarch64__) && !defined(LB_STRICT_ORDER)
#define TL8(a)    (*(uint8_t *)(mem_ + (uint32_t)(a)))
#define TL16(a)   (*(u16u *)(mem_ + (uint32_t)(a)))
#define TL32(a)   (*(u32u *)(mem_ + (uint32_t)(a)))
#define TS8(a, v)  (*(uint8_t *)(mem_ + (uint32_t)(a)) = (v))
#define TS16(a, v) (*(u16u *)(mem_ + (uint32_t)(a)) = (v))
#define TS32(a, v) (*(u32u *)(mem_ + (uint32_t)(a)) = (v))
#elif defined(__aarch64__)
static inline uint8_t TL8(uint32_t a) { return __atomic_load_n(MEM + a, __ATOMIC_ACQUIRE); }
static inline void TS8(uint32_t a, uint8_t v) { __atomic_store_n(MEM + a, v, __ATOMIC_RELEASE); }
#define TSO_PAIR(n, T, mask) \
static inline T TL##n(uint32_t a) { \
    if (__builtin_expect(!(a & mask), 1)) return __atomic_load_n((T *)(MEM + a), __ATOMIC_ACQUIRE); \
    T v; memcpy(&v, MEM + a, sizeof v); __atomic_thread_fence(__ATOMIC_ACQUIRE); return v; } \
static inline void TS##n(uint32_t a, T v) { \
    if (__builtin_expect(!(a & mask), 1)) { __atomic_store_n((T *)(MEM + a), v, __ATOMIC_RELEASE); return; } \
    __atomic_thread_fence(__ATOMIC_RELEASE); memcpy(MEM + a, &v, sizeof v); }
TSO_PAIR(16, uint16_t, 1)
TSO_PAIR(32, uint32_t, 3)
#else
#define TL8(a) M8(a)
#define TL16(a) M16(a)
#define TL32(a) M32(a)
#define TS8(a, v) (M8(a) = (v))
#define TS16(a, v) (M16(a) = (v))
#define TS32(a, v) (M32(a) = (v))
#endif
