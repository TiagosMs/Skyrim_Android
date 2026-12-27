/* ARM64 AAPCS64 <-> preserve_none fixed-register lifted ABI trampolines.
 *
 * Lifted functions (lbgen) are compiled with:
 *   __attribute__((preserve_none)) + -ffixed-x20..-ffixed-x28
 *   x20 = CPU *c, x21 = uint8_t *MEM, w22..w28 = eax, ecx, edx, ebx, esp, ebp, esi.
 *   c->r[7] = edi (only loaded/stored by functions that touch edi).
 *
 * Inside lifted functions, eax..esi are ordinary SSA locals loaded from w22..w28
 * on entry and transported via w22..w28 across calls/returns (0 memory spills
 * between lifted functions, full LLVM SSA optimization, no reserved-reg bugs).
 *
 * Host C runtime code (main) uses standard AAPCS64 (x19..x28 and d8..d15 callee-saved).
 */
#if defined(__aarch64__)
.text

/* Host (AAPCS64) -> Lifted (preserve_none fixed-reg):
 *   void rt_enter_lifted(CPU *c, uint8_t *mem, void (*fn)(void)) */
.align 4
.global rt_enter_lifted
.hidden rt_enter_lifted
.type rt_enter_lifted, %function
rt_enter_lifted:
    stp x29, x30, [sp, #-160]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    stp x25, x26, [sp, #64]
    stp x27, x28, [sp, #80]
    stp d8,  d9,  [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]

    mov x20, x0
    mov x21, x1
    ldp w22, w23, [x20, #0]
    ldp w24, w25, [x20, #8]
    ldp w26, w27, [x20, #16]
    ldr w28,      [x20, #24]

    blr x2

    stp w22, w23, [x20, #0]
    stp w24, w25, [x20, #8]
    stp w26, w27, [x20, #16]
    str w28,      [x20, #24]

    ldp d14, d15, [sp, #144]
    ldp d12, d13, [sp, #128]
    ldp d10, d11, [sp, #112]
    ldp d8,  d9,  [sp, #96]
    ldp x27, x28, [sp, #80]
    ldp x25, x26, [sp, #64]
    ldp x23, x24, [sp, #48]
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #160
    ret
.size rt_enter_lifted, .-rt_enter_lifted

/* Lifted -> rt_call(CPU *c, uint32_t target):
 *   void rt_call_bridge(uint32_t target)
 * Spills w22..w28 -> c->r[0..6], calls rt_call(c, target), reloads c->r[0..6] -> w22..w28.
 * x19, x20 (c), x21 (MEM), d8..d15 are preserved by AAPCS64 callee rt_call. */
.align 4
.global rt_call_bridge
.hidden rt_call_bridge
.type rt_call_bridge, %function
rt_call_bridge:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    stp w22, w23, [x20, #0]
    stp w24, w25, [x20, #8]
    stp w26, w27, [x20, #16]
    str w28,      [x20, #24]
    mov w1, w0
    mov x0, x20
    bl  rt_call
    ldp w22, w23, [x20, #0]
    ldp w24, w25, [x20, #8]
    ldp w26, w27, [x20, #16]
    ldr w28,      [x20, #24]
    ldp x29, x30, [sp], #16
    ret
.size rt_call_bridge, .-rt_call_bridge

/* Lifted -> Host Win32/D3D9 thunk fn(CPU *c):
 *   void rt_thunk_bridge(ShimFn fn) */
.align 4
.global rt_thunk_bridge
.hidden rt_thunk_bridge
.type rt_thunk_bridge, %function
rt_thunk_bridge:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    stp w22, w23, [x20, #0]
    stp w24, w25, [x20, #8]
    stp w26, w27, [x20, #16]
    str w28,      [x20, #24]
    mov x8, x0
    mov x0, x20
    blr x8
    ldp w22, w23, [x20, #0]
    ldp w24, w25, [x20, #8]
    ldp w26, w27, [x20, #16]
    ldr w28,      [x20, #24]
    ldp x29, x30, [sp], #16
    ret
.size rt_thunk_bridge, .-rt_thunk_bridge

/* Lifted -> rt_call_ic2(CPU *c, uint32_t t, const FnEntry **c0, const FnEntry **c1):
 *   void rt_ic2_miss_bridge(uint32_t t, const FnEntry **c0, const FnEntry **c1) */
.align 4
.global rt_ic2_miss_bridge
.hidden rt_ic2_miss_bridge
.type rt_ic2_miss_bridge, %function
rt_ic2_miss_bridge:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    stp w22, w23, [x20, #0]
    stp w24, w25, [x20, #8]
    stp w26, w27, [x20, #16]
    str w28,      [x20, #24]
    mov x3, x2
    mov x2, x1
    mov w1, w0
    mov x0, x20
    bl  rt_call_ic2
    ldp w22, w23, [x20, #0]
    ldp w24, w25, [x20, #8]
    ldp w26, w27, [x20, #16]
    ldr w28,      [x20, #24]
    ldp x29, x30, [sp], #16
    ret
.size rt_ic2_miss_bridge, .-rt_ic2_miss_bridge
#endif
