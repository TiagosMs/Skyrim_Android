/* Native ARM64 HLE overrides compiled directly into lbgen (same fixed-register
 * preserve_none ABI as lifted TESV.exe functions -> ZERO spill/reload overhead
 * and full cross-TU inlining under ThinLTO!). */
#include "funcs_exe.h"
#include "lift_prelude.h"
#ifdef GAME_SKYRIM
#include "skyrim_build_defaults.h"
#endif

#if defined(GAME_SKYRIM) && (SKYRIM_BUILD_PE_TIMESTAMP == 0x51437CE5u)

/* Host C zlib 1.2.3 HLE implementations in runtime/skyrim_shims.c (AAPCS64). */
extern void hle_91A580(CPU *c);
extern void hle_91A5E0(CPU *c);
extern void hle_91A6B0(CPU *c);
extern void hle_91A7C0(CPU *c);
extern void hle_91BDC0(CPU *c);
extern void hle_91D5F0(CPU *c);
extern void hle_91D810(CPU *c);
extern void hle_91BE90(CPU *c);
extern void hle_91C670(CPU *c);

#if defined(__aarch64__) && defined(LB_REG_ABI)
#define ZLIB_WRAP(addr) \
LIFT_FN void f_##addr LIFT_SIG { \
    rt_thunk_bridge(hle_##addr); \
}
#else
#define ZLIB_WRAP(addr) \
LIFT_FN void f_##addr LIFT_SIG { \
    hle_##addr(c); \
}
#endif

ZLIB_WRAP(91A580)
ZLIB_WRAP(91A5E0)
ZLIB_WRAP(91A6B0)
ZLIB_WRAP(91A7C0)
ZLIB_WRAP(91BDC0)
ZLIB_WRAP(91D5F0)
ZLIB_WRAP(91D810)
ZLIB_WRAP(91BE90)
ZLIB_WRAP(91C670)

/* Static MSVC CRT memset / memcpy / memmove -> direct ARM64 NEON libc (0 spills!) */
LIFT_FN void f_F52240 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t dst = M32(esp + 4u), val = M32(esp + 8u), n = M32(esp + 12u);
    if (n) memset(mem_ + dst, (int)(val & 0xFFu), n);
    eax = dst;
    esp += 4u;
    SPILL_D_NOEDI();
}

LIFT_FN void f_F52E30 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t dst = M32(esp + 4u), src = M32(esp + 8u), n = M32(esp + 12u);
    if (n) memmove(mem_ + dst, mem_ + src, n);
    eax = dst;
    esp += 4u;
    SPILL_D_NOEDI();
}

LIFT_FN void f_F537F0 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t dst = M32(esp + 4u), src = M32(esp + 8u), n = M32(esp + 12u);
    if (n) memmove(mem_ + dst, mem_ + src, n);
    eax = dst;
    esp += 4u;
    SPILL_D_NOEDI();
}

/* BSCRC32 byte-step (0xD6AD70): 8-branch software loop -> 1-cycle ARMv8 CRC32B instruction! */
LIFT_FN void f_D6AD70 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t v = M32(esp + 4u);
#if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
    eax = __builtin_arm_crc32b(v, 0u);
#else
    for (int k = 0; k < 8; k++)
        v = (v & 1u) ? ((v >> 1) ^ 0xEDB88320u) : (v >> 1);
    eax = v;
#endif
    esp += 4u;
    SPILL_D_NOEDI();
}

/* NiPoint3::Dot (0x472550): direct ARM64 FMA dot product (thiscall, 1 ptr arg -> ST(0)). */
LIFT_FN void f_472550 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t a = M32(esp + 4u);
    float r = MF32(a) * MF32(ecx) + MF32(a + 4u) * MF32(ecx + 4u) + MF32(a + 8u) * MF32(ecx + 8u);
    fpush(c, (double)r);
    esp += 8u;
    SPILL_D_NOEDI();
}

/* Fallback declarations for rare error / non-ASCII / first-time-TLS paths. */
LIFT_FN void f_F5372D_guest LIFT_SIG;
LIFT_FN void f_F52394_guest LIFT_SIG;
LIFT_FN void f_F52317_guest LIFT_SIG;
LIFT_FN void f_F52591_guest LIFT_SIG;
LIFT_FN void f_F5D79F_guest LIFT_SIG;
LIFT_FN void f_F5D818_guest LIFT_SIG;

/* strcat_s (0xF5372D) — #1 PGO hotspot (4.44B block counts) */
LIFT_FN void f_F5372D LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t dst = M32(esp + 4u), dstsz = M32(esp + 8u), src = M32(esp + 12u);
    if (__builtin_expect(dst && dstsz && src, 1)) {
        size_t len = strnlen((const char *)(mem_ + dst), dstsz);
        if (__builtin_expect(len < dstsz, 1)) {
            size_t rem = dstsz - len;
            size_t slen = strnlen((const char *)(mem_ + src), rem);
            if (__builtin_expect(slen < rem, 1)) {
                memmove(mem_ + dst + len, mem_ + src, slen + 1u);
                eax = 0u;
                esp += 4u;
                SPILL_D_NOEDI();
                return;
            }
        }
    }
    f_F5372D_guest(LIFT_ARG);
}

/* strcpy_s (0xF52394) — #2 PGO hotspot (3.84B block counts) */
LIFT_FN void f_F52394 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t dst = M32(esp + 4u), dstsz = M32(esp + 8u), src = M32(esp + 12u);
    if (__builtin_expect(dst && dstsz && src, 1)) {
        size_t slen = strnlen((const char *)(mem_ + src), dstsz);
        if (__builtin_expect(slen < dstsz, 1)) {
            memmove(mem_ + dst, mem_ + src, slen + 1u);
            eax = 0u;
            esp += 4u;
            SPILL_D_NOEDI();
            return;
        }
    }
    f_F52394_guest(LIFT_ARG);
}

/* memcpy_s (0xF52317) — 1.17B block counts */
LIFT_FN void f_F52317 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t dst = M32(esp + 4u), dstsz = M32(esp + 8u), src = M32(esp + 12u), count = M32(esp + 16u);
    if (count == 0u) {
        eax = 0u;
        esp += 4u;
        SPILL_D_NOEDI();
        return;
    }
    if (__builtin_expect(dst && src && count <= dstsz, 1)) {
        memmove(mem_ + dst, mem_ + src, count);
        eax = 0u;
        esp += 4u;
        SPILL_D_NOEDI();
        return;
    }
    f_F52317_guest(LIFT_ARG);
}

/* _stricmp (0xF52591) — #3 PGO hotspot (3.70B block counts) */
LIFT_FN void f_F52591 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t s1 = M32(esp + 4u), s2 = M32(esp + 8u);
    if (__builtin_expect(M32(0x1BBEBC0u) == 0u && s1 && s2, 1)) {
        const uint8_t *p1 = mem_ + s1, *p2 = mem_ + s2;
        uint32_t a, b;
        do {
            a = *p1++;
            if ((uint32_t)(a - 0x41u) <= 0x19u) a += 0x20u;
            b = *p2++;
            if ((uint32_t)(b - 0x41u) <= 0x19u) b += 0x20u;
        } while (a && a == b);
        eax = a - b;
        esp += 4u;
        SPILL_D_NOEDI();
        return;
    }
    f_F52591_guest(LIFT_ARG);
}

/* _getptd_noexit (0xF5D79F) & _getptd (0xF5D818) — eliminates ~3.0B TLS/indirect-call transitions */
LIFT_FN void f_F5D79F LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t ti = M32(0x12DE8E0u);
    if (__builtin_expect(ti < 576u, 1)) {
        uint32_t p = ti < 64u ? M32(c->fs_base + 0xE10u + 4u * ti)
                              : M32(c->fs_base + 0x1800u + 4u * (ti - 64u));
        if (__builtin_expect(p != 0u, 1)) {
            eax = p;
            esp += 4u;
            SPILL_D_NOEDI();
            return;
        }
    }
    f_F5D79F_guest(LIFT_ARG);
}

LIFT_FN void f_F5D818 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t ti = M32(0x12DE8E0u);
    if (__builtin_expect(ti < 576u, 1)) {
        uint32_t p = ti < 64u ? M32(c->fs_base + 0xE10u + 4u * ti)
                              : M32(c->fs_base + 0x1800u + 4u * (ti - 64u));
        if (__builtin_expect(p != 0u, 1)) {
            eax = p;
            esp += 4u;
            SPILL_D_NOEDI();
            return;
        }
    }
    f_F5D818_guest(LIFT_ARG);
}

/* BSCRC16 uppercase string hash (0xA50620) — 2.81B block counts */
LIFT_FN void f_A50620 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t out = M32(esp + 4u), s = M32(esp + 8u);
    const int8_t *p = (const int8_t *)(mem_ + s);
    const uint16_t *tab = (const uint16_t *)(mem_ + 0x110D830u);
    uint32_t h = 0u, len = 0u;
    int32_t ch = *p;
    while (ch != 0) {
        p++;
        if (ch >= 0x61 && ch <= 0x7A) ch -= 0x20;
        h = (h >> 8) ^ (uint32_t)tab[((uint32_t)ch ^ h) & 0xFFu];
        ch = *p;
        len++;
    }
    M32(out) = h;
    eax = len;
    esp += 4u;
    SPILL_D_NOEDI();
}

/* BSCRC32 charmap string hash (0xA4A4E0) — 2.66B block counts */
LIFT_FN void f_A4A4E0 LIFT_SIG {
    LIFT_PROLOGUE_NOEDI();
    uint32_t out = M32(esp + 4u), s = M32(esp + 8u), rem = M32(esp + 12u), cmap = M32(esp + 16u);
    const uint32_t *tab = (const uint32_t *)(mem_ + 0x110D240u);
    uint32_t h = 0u, len = 0u;
    while (rem != 0u) {
        uint32_t idx = (uint32_t)(int32_t)(int8_t)mem_[s++];
        uint32_t ch = (uint32_t)(int32_t)(int8_t)mem_[cmap + idx];
        rem--;
        if (ch == 0u) break;
        h = (h >> 8) ^ tab[(ch ^ h) & 0xFFu];
        len++;
    }
    M32(out) = h;
    eax = len;
    esp += 4u;
    SPILL_D_NOEDI();
}

#endif
