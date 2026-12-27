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

#endif
