"""Static recompiler: lifts x86-32 functions discovered by discover.py into C.

Usage: lift.py LEGOBatman.exe functions.json outdir

Each guest function at address A becomes `void f_A(CPU *c)`. Registers and
flags are C locals; they are spilled to CPU before any call or return.
Unsupported instructions become rt_unimpl() traps carrying their address,
so a missing feature fails loudly at runtime instead of silently.
"""
import json
import os
import sys

import capstone
import pefile
from capstone import x86

import peimg

EXE, FUNCS, OUT = sys.argv[1:4]
MOD = sys.argv[4] if len(sys.argv) > 4 else "exe"
NEW_BASE = int(sys.argv[5], 16) if len(sys.argv) > 5 else None
FILES = int(os.environ.get("LIFT_FILES", 64 if MOD == "exe" else 24))

pe, BASE, img = peimg.load(EXE, NEW_BASE)
img = bytes(img)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.detail = True

data = json.load(open(FUNCS))
iat = {int(k, 16): v for k, v in data["iat"].items()}
jump_tables = {int(k, 16): [int(t, 16) for t in v] for k, v in data["jump_tables"].items()}

JUNK = {
    "in", "out", "insb", "insd", "insw", "outsb", "outsd", "outsw", "hlt", "retf", "iretd",
    "les", "lds", "arpl", "bound", "into", "sti", "cli", "daa", "das", "aaa", "aas", "aam",
    "aad", "salc", "sldt", "lcall", "ljmp", "xabort", "int1", "fstpnce", "lock sbb",
    "fbld", "loope", "loopne", "enter", "jo", "jno",
}


def decode_block(a, b):
    return list(md.disasm(img[a - BASE:b - BASE], a))


def import_via(t):
    """Import name if `t` is the IAT slot itself or a `jmp [iat]` stub."""
    if t in iat:
        return iat[t]
    if not (BASE <= t < BASE + len(img) - 6):
        return ""
    if img[t - BASE] == 0xFF and img[t - BASE + 1] == 0x25:
        return iat.get(int.from_bytes(img[t - BASE + 2:t - BASE + 6], "little"), "")
    return ""


REG32 = ["eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"]
REG16 = {"ax": "eax", "cx": "ecx", "dx": "edx", "bx": "ebx", "sp": "esp", "bp": "ebp",
         "si": "esi", "di": "edi"}
REG8L = {"al": "eax", "cl": "ecx", "dl": "edx", "bl": "ebx"}
REG8H = {"ah": "eax", "ch": "ecx", "dh": "edx", "bh": "ebx"}
UT = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t", 8: "uint64_t"}
ST_ = {1: "int8_t", 2: "int16_t", 4: "int32_t", 8: "int64_t"}
BITS = {1: 8, 2: 16, 4: 32}
SPILL_D = "SPILL_D();"
RELOAD_D = "RELOAD_D();"
SPILL_H = "SPILL_H();"
RELOAD_H = "RELOAD_H();"


CMP_PRED = {"eq": "a_ == b_", "lt": "a_ < b_", "le": "a_ <= b_", "unord": "a_ != a_ || b_ != b_",
            "neq": "!(a_ == b_)", "nlt": "!(a_ < b_)", "nle": "!(a_ <= b_)", "ord": "a_ == a_ && b_ == b_"}




# Fences for running guest threads on several ARM cores at once. Off by
# default: 0.9-0.11 showed they don't make multi-core safe, and the runtime
# pins guest threads to one core instead. LIFT_MEMORDER=1 turns them on.
MEMORDER = os.environ.get("LIFT_MEMORDER") == "1"
# x86 ordering (TSO) on ARM the way FEX-Emu does it: integer loads/stores of
# memory other threads can see use load-acquire/store-release (TL*/TS* in
# lift_prelude.h), so guest threads can run on several cores. On by default;
# LIFT_TSO=0 emits plain accesses.
TSO = os.environ.get("LIFT_TSO", "1") == "1"


def stack_op(i, op, frame):
    """Is memory operand `op` this thread's own stack (or its TEB)?"""
    if op.mem.base and i.reg_name(op.mem.base) in (("esp", "ebp") if frame else ("esp",)):
        return True
    return bool(op.mem.segment and i.reg_name(op.mem.segment) == "fs")


def shared_load(i, frame):
    """Does `i` read memory that other threads may write (not this thread's stack)?"""
    if not MEMORDER:
        return False
    for op in i.operands:
        if op.type == x86.X86_OP_MEM and (op.access & 1) and i.mnemonic != "lea":
            if op.mem.base and i.reg_name(op.mem.base) in (("esp", "ebp") if frame else ("esp",)):
                continue
            if op.mem.segment and i.reg_name(op.mem.segment) == "fs":
                continue
            return True
    return False


def mem_order(i, lines, frame=False):
    """x86 keeps stores in order across cores and makes locked ops full
    fences; ARM does neither. Order every store that is not to the thread's
    own stack (esp-based, or ebp-based in a push ebp/mov ebp,esp function)
    and fence around locked instructions."""
    if not MEMORDER:
        return lines
    mn = i.mnemonic
    if mn.startswith("lock ") or (mn == "xchg" and any(op.type == x86.X86_OP_MEM for op in i.operands)):
        return ["FULL_FENCE();"] + lines + ["FULL_FENCE();"]
    for op in i.operands:
        if op.type == x86.X86_OP_MEM and (op.access & 2):
            if op.mem.base and i.reg_name(op.mem.base) in (("esp", "ebp") if frame else ("esp",)):
                continue
            if op.mem.segment and i.reg_name(op.mem.segment) == "fs":
                continue
            return ["ST_FENCE();"] + lines
    return lines

class Unsupported(Exception):
    pass


# Guest functions implemented on the host instead (runtime defines f_X).
HOST_OVERRIDES_BATMAN = {
    "exe": {0x51E280,   # IsXInputDevice via WMI -> runtime/input.c
            0x6C42C0,   # Video Settings item input (VSync = touch toggle) -> runtime/touch.cpp
            0x6C80D0,   # Video Settings draw (scale / button layout values) -> runtime/touch.cpp
            0x7401A0,   # qsort: refills the filtered display mode list -> runtime/touch.cpp
            0x524860},  # pcconfig "Widescreen" setter: forced to From Screen-Res -> runtime/touch.cpp
}
HOST_OVERRIDES_MARVEL = {
    "exe": {0x584500,   # text lookup by key: Video Settings labels -> runtime/touch.cpp
            0x8E9F60,   # Video Settings values (scale / button layout / touch) -> runtime/touch.cpp
            0x8E31B0,   # Video Settings input (Refresh/VSync rows become toggles) -> runtime/touch.cpp
            0x6D3600,   # refresh rate next \ swallowed on the Nintendo row -> runtime/touch.cpp
            0x6D3670,   # refresh rate prev /
            0x6D8F00,   # pcconfig Widescreen/AspectRatio setter: forced to From Screen-Res
            0x6D8ED0, 0x6D8F70, 0x6D8FB0, 0x6D3BD0, 0x6D9000,  # quality setters: forced low
            0x6D9040, 0x6D9070, 0x6D90A0, 0x6D90D0, 0x6D9100, 0x6D9130, 0x6D9160,  # effect toggles: off
            0x6D9190, 0x6D91C0, 0x6D9280, 0x6D91F0, 0x6D9220, 0x6D9250, 0x6D3DC0,
            0x6DAF30,   # quality defaults by GPU vendor: forced low (save/low_quality.txt)
            0x6E7AA0},  # runtime shader compile (D3DCompile): serialised -> runtime/marvel_shims.c
    "d3dc": {0x9066C20, 0x9067AD0},  # D3DCompile/D3DPreprocess: progress, timing, warm-up gate -> runtime/marvel_shims.c
}
HOST_OVERRIDES_SKYRIM = {
    "exe": {
        # Statically-linked zlib 1.2.3 (BSA & savegame inflate/deflate) -> native ARM64 libz
        0x91A580, 0x91A5E0, 0x91A6B0, 0x91A7C0, 0x91BDC0,
        0x91BE90, 0x91C670, 0x91D5F0, 0x91D810,
        # Statically-linked MSVC CRT memset / memcpy / memmove / safe string / strcmp / TLS PTD -> native ARM64
        0xF52240, 0xF52E30, 0xF537F0,
        0xF5372D, 0xF52394, 0xF52317, 0xF52591, 0xF5D180, 0xF5D79F, 0xF5D818,
        # Profiled 3D gameplay hotspots -> ARMv8 CRC32B, FMA dot, BSCRC hashes, BSFixedString atomics, path/array scan
        0xD6AD70, 0x472550, 0xA50620, 0xA4A4E0,
        0xA42400, 0x8B57F0, 0xA50A30, 0xA51C20, 0xA511B0, 0xA50D50,
    },
} if pe.FILE_HEADER.TimeDateStamp == 0x51437CE5 else {}
# LIFT_GAME=marvel|skyrim selects the overrides (runtime built with -DGAME_MARVEL / -DGAME_SKYRIM).
HOST_OVERRIDES = {"marvel": HOST_OVERRIDES_MARVEL, "skyrim": HOST_OVERRIDES_SKYRIM}.get(
    os.environ.get("LIFT_GAME"), HOST_OVERRIDES_BATMAN)

# Flag bitmask for function-wide backward CFG liveness analysis (dead-flag elimination).
FC, FZ, FS, FO, FP = 1, 2, 4, 8, 16
FALL = FC | FZ | FS | FO | FP
COND_USE = {
    "o": FO, "no": FO, "b": FC, "ae": FC, "e": FZ, "ne": FZ,
    "be": FC | FZ, "a": FC | FZ, "s": FS, "ns": FS, "p": FP, "np": FP,
    "l": FS | FO, "ge": FS | FO, "le": FZ | FS | FO, "g": FZ | FS | FO,
}


def insn_flag_use_kill(i):
    """Conservative (gen, kill) x86 flag masks for instruction `i`.
    `gen`: flags potentially read before write; `kill`: flags unconditionally overwritten."""
    b = i.bytes
    k = 0
    while k < len(b) and b[k] in (0x9B, 0x66, 0xF2, 0xF3, 0x2E, 0x3E, 0x26, 0x36, 0x64, 0x65):
        k += 1
    if k < len(b) and 0xD8 <= b[k] <= 0xDF:
        op, modrm = b[k], b[k + 1]
        if (modrm >> 6) == 3:
            reg = (modrm >> 3) & 7
            if op in (0xDA, 0xDB) and reg in (0, 1, 2, 3):
                return ([FC, FZ, FC | FZ, FP][reg], 0)
            if op in (0xDB, 0xDF) and reg in (5, 6):
                return (0, FALL)
        return (0, 0)

    mn = i.mnemonic
    if mn.startswith("lock "):
        mn = mn[5:]
    ops = i.operands

    if mn in ("add", "sub", "cmp", "and", "or", "xor", "test", "neg", "xadd"):
        return (0, FALL)
    if mn in ("adc", "sbb"):
        return (FC, FALL)
    if mn in ("inc", "dec"):
        return (0, FZ | FS | FO | FP)
    if mn in ("imul", "mul"):
        return (0, FC | FO)
    if mn in ("shl", "sal", "shr", "sar"):
        nz = (len(ops) == 1) or (ops[1].type == x86.X86_OP_IMM and (ops[1].imm & 31) != 0)
        return (0, FALL if nz else 0)
    if mn in ("rol", "ror"):
        nz = (len(ops) == 1) or (ops[1].type == x86.X86_OP_IMM and (ops[1].imm & 31) != 0)
        return (0, (FC | FO) if nz else 0)
    if mn in ("rcl", "rcr"):
        return (FC, 0)
    if mn in ("shld", "shrd"):
        nz = ops[2].type == x86.X86_OP_IMM and (ops[2].imm & 31) != 0
        return (0, FALL if nz else 0)
    if mn in ("bt", "bts", "btr", "btc", "clc", "stc"):
        return (0, FC)
    if mn == "cmc":
        return (FC, FC)
    if mn == "cmpxchg":
        return (0, FALL)
    if mn == "cmpxchg8b" or mn in ("bsf", "bsr"):
        return (0, FZ)
    if mn in ("ucomiss", "comiss", "ucomisd", "comisd"):
        return (0, FALL)
    if mn == "sahf":
        return (0, FC | FP | FZ | FS)
    if mn == "lahf":
        return (FC | FP | FZ | FS, 0)
    if mn == "pushfd":
        return (FALL, 0)
    if mn == "popfd":
        return (0, FALL)
    if mn.startswith("set") and mn[3:] in COND_USE:
        return (COND_USE[mn[3:]], 0)
    if mn.startswith("cmov") and mn[4:] in COND_USE:
        return (COND_USE[mn[4:]], 0)
    if mn.startswith("j") and mn[1:] in COND_USE:
        return (COND_USE[mn[1:]], 0)
    parts = mn.split()
    tail = parts[-1]
    if tail in ("cmpsb", "cmpsw", "cmpsd", "scasb", "scasw", "scasd"):
        return (0, 0 if len(parts) > 1 else FALL)
    return (0, 0)


class Lifter:
    def __init__(self, fstart, blocks, all_funcs):
        self.frame = False
        self.f = fstart
        self.blocks = blocks  # list of (start, end)
        self.block_starts = {a for a, _ in blocks}
        self.all_funcs = all_funcs
        self.out = []
        self.calls = set()
        self.need_dispatch = False
        self._lf = FALL
        self.used_xmm = set()
        self.max_xst = 0
        self._xst_d = None
        self.x87_ssa_ops = 0

    # ---------------- operands ----------------
    def reg_get(self, r):
        if r in REG32:
            return r
        if r in REG16:
            return "((uint16_t)%s)" % REG16[r]
        if r in REG8L:
            return "((uint8_t)%s)" % REG8L[r]
        if r in REG8H:
            return "((uint8_t)(%s >> 8))" % REG8H[r]
        if r in ("cs", "ds", "es", "ss", "fs", "gs"):
            return "((uint16_t)0x%X)" % {"cs": 0x23, "ds": 0x2B, "es": 0x2B, "ss": 0x2B, "fs": 0x53, "gs": 0x2B}[r]
        raise Unsupported("reg " + r)

    def reg_set(self, r, e):
        if r in REG32:
            return "%s = (uint32_t)(%s);" % (r, e)
        if r in REG16:
            g = REG16[r]
            return "%s = (%s & 0xFFFF0000u) | (uint16_t)(%s);" % (g, g, e)
        if r in REG8L:
            g = REG8L[r]
            return "%s = (%s & 0xFFFFFF00u) | (uint8_t)(%s);" % (g, g, e)
        if r in REG8H:
            g = REG8H[r]
            return "%s = (%s & 0xFFFF00FFu) | ((uint32_t)(uint8_t)(%s) << 8);" % (g, g, e)
        raise Unsupported("reg " + r)

    def addr(self, i, op):
        m = op.mem
        parts = []
        for r in (m.base, m.index):
            if r and i.reg_name(r) in ("bx", "si", "di", "bp"):
                raise Unsupported("addr16")
        if m.base:
            parts.append(i.reg_name(m.base))
        if m.index:
            idx = i.reg_name(m.index)
            parts.append("%s*%d" % (idx, m.scale) if m.scale != 1 else idx)
        disp = m.disp & 0xFFFFFFFF
        if disp or not parts:
            parts.append("0x%Xu" % disp)
        if m.segment and i.reg_name(m.segment) == "fs":
            parts.append("c->fs_base")
        elif m.segment and i.reg_name(m.segment) not in ("ds", "ss", "es", "cs"):
            raise Unsupported("segment")
        return "(uint32_t)(%s)" % " + ".join(parts)

    def mem(self, size, a):
        return {1: "M8", 2: "M16", 4: "M32", 8: "M64"}[size] + "(" + a + ")"

    def get(self, i, op, size=None):
        size = size or op.size
        if op.type == x86.X86_OP_REG:
            return self.reg_get(i.reg_name(op.reg))
        if op.type == x86.X86_OP_IMM:
            v = op.imm & ((1 << (8 * size)) - 1)
            return "(%s)0x%Xu" % (UT[size], v)
        if op.type == x86.X86_OP_MEM:
            if getattr(self, "_lk", False):
                return "old_"
            if TSO and size in (1, 2, 4) and not stack_op(i, op, self.frame):
                return "TL%d(%s)" % (size * 8, self.addr(i, op))
            return self.mem(size, self.addr(i, op))
        raise Unsupported("operand")

    def set(self, i, op, e):
        if op.type == x86.X86_OP_REG:
            return self.reg_set(i.reg_name(op.reg), e)
        if op.type == x86.X86_OP_MEM:
            if getattr(self, "_lk", False):
                return "new_ = (%s)(%s);" % (UT[op.size], e)
            if TSO and op.size in (1, 2, 4) and not stack_op(i, op, self.frame):
                return "TS%d(%s, (%s)(%s));" % (op.size * 8, self.addr(i, op), UT[op.size], e)
            return "%s = (%s)(%s);" % (self.mem(op.size, self.addr(i, op)), UT[op.size], e)
        raise Unsupported("set operand")

    # ---------------- conditions ----------------
    COND = {
        "o": "f.of", "no": "!f.of", "b": "f.cf", "ae": "!f.cf", "e": "f.zf", "ne": "!f.zf",
        "be": "(f.cf || f.zf)", "a": "(!f.cf && !f.zf)", "s": "f.sf", "ns": "!f.sf",
        "p": "f.pf", "np": "!f.pf", "l": "(f.sf != f.of)", "ge": "(f.sf == f.of)",
        "le": "(f.zf || f.sf != f.of)", "g": "(!f.zf && f.sf == f.of)",
    }

    # ---------------- control flow ----------------
    def goto(self, t):
        if t in self.block_starts:
            return "goto L_%X;" % t
        if t in self.all_funcs:
            self.calls.add(t)
            return "{ %s f_%X(LIFT_ARG); return; }" % (SPILL_D, t)
        return "{ %s RT_CALL_BRIDGE(0x%Xu); return; }" % (SPILL_D, t)

    def call_direct(self, t, ret):
        if t in self.all_funcs:
            self.calls.add(t)
            return "esp -= 4; M32(esp) = 0x%Xu; %s f_%X(LIFT_ARG); %s" % (ret, SPILL_D, t, RELOAD_D)
        return "esp -= 4; M32(esp) = 0x%Xu; %s RT_CALL_BRIDGE(0x%Xu); %s" % (ret, SPILL_D, t, RELOAD_D)

    def indirect_jump(self, i, target_expr):
        self.need_dispatch = True
        return "{ jt_ = %s; goto L_dispatch; }" % target_expr

    # ---------------- instruction lifting ----------------
    def lift(self, i):
        mn = i.mnemonic
        ops = i.operands
        nxt = i.address + i.size
        o = []
        e = o.append

        if mn in JUNK:
            raise Unsupported("junk " + mn)
        locked = mn.startswith("lock ")
        if locked:
            mn = mn[5:]
        # Locked read-modify-write on memory (and xchg with memory, always
        # locked on x86) must be atomic on the host: game threads run on
        # separate host threads. cmpxchg/xadd/cmpxchg8b are atomic already.
        if mn == "xchg" and any(op.type == x86.X86_OP_MEM for op in ops):
            m, r = (ops[0], ops[1]) if ops[0].type == x86.X86_OP_MEM else (ops[1], ops[0])
            T = UT[m.size]
            e("{ %s o_ = __atomic_exchange_n((%s *)(mem_ + %s), (%s)%s, __ATOMIC_SEQ_CST); %s }" % (
                T, T, self.addr(i, m), T, self.get(i, r), self.set(i, r, "o_")))
            return o
        if locked and mn in ("bts", "btr", "btc") and ops[0].type == x86.X86_OP_MEM:
            a = self.addr(i, ops[0])
            if ops[1].type == x86.X86_OP_REG:
                r = self.get(i, ops[1], 4)
                w, bb = "(%s + (uint32_t)(((int32_t)%s >> 5) * 4))" % (a, r), "(%s & 31)" % r
            else:
                w, bb = "(%s)" % a, "%d" % (ops[1].imm & 31)
            fn = {"bts": "__atomic_fetch_or", "btr": "__atomic_fetch_and", "btc": "__atomic_fetch_xor"}[mn]
            mask = ("~(1u << %s)" if mn == "btr" else "(1u << %s)") % bb
            e("{ uint32_t w_ = %s; uint32_t o_ = %s((uint32_t *)(mem_ + w_), %s, __ATOMIC_SEQ_CST); "
              "f.cf = (o_ >> %s) & 1; }" % (w, fn, mask, bb))
            return o
        if locked and not getattr(self, "_lk", False) and ops and ops[0].type == x86.X86_OP_MEM and \
                mn in ("add", "sub", "adc", "sbb", "and", "or", "xor", "inc", "dec", "neg", "not"):
            T = UT[ops[0].size]
            la = self.addr(i, ops[0])
            self._lk = True
            saved_lf = self._lf
            self._lf = FALL
            try:
                body = self.lift(i)
            finally:
                self._lk = False
                self._lf = saved_lf
            e("{ uint32_t la_ = %s; %s old_, new_; Flags f0_ = f; do { f = f0_; "
              "old_ = __atomic_load_n((%s *)(mem_ + la_), __ATOMIC_SEQ_CST); new_ = old_; %s } "
              "while (!__atomic_compare_exchange_n((%s *)(mem_ + la_), &old_, new_, 0, __ATOMIC_SEQ_CST, "
              "__ATOMIC_SEQ_CST)); }" % (la, T, T, " ".join(body), T))
            return o

        # x87 is decoded from raw opcode bytes (capstone's register forms are ambiguous)
        b = i.bytes
        k = 0
        while k < len(b) and b[k] in (0x9B, 0x66, 0xF2, 0xF3, 0x2E, 0x3E, 0x26, 0x36, 0x64, 0x65):
            k += 1
        if k < len(b) and 0xD8 <= b[k] <= 0xDF:
            return self.lift_x87(i, b[k], b[k + 1])
        if mn in ("wait", "fwait"):
            return []

        if mn == "nop":
            return []
        if mn == "mov":
            e(self.set(i, ops[0], self.get(i, ops[1])))
        elif mn in ("movzx", "movsx"):
            src = self.get(i, ops[1])
            if mn == "movsx":
                src = "(%s)(%s)%s" % (UT[ops[0].size], ST_[ops[1].size], src)
            e(self.set(i, ops[0], src))
        elif mn == "lea":
            e(self.set(i, ops[0], self.addr(i, ops[1])))
        elif mn == "push":
            v = self.get(i, ops[0], 4 if ops[0].type == x86.X86_OP_IMM else ops[0].size)
            if ops[0].type == x86.X86_OP_REG and i.reg_name(ops[0].reg) in ("cs", "ds", "es", "fs", "gs", "ss"):
                e("esp -= 4; M16(esp) = %s;" % v)  # a segment push moves esp by 4
            elif ops[0].size == 2 and ops[0].type != x86.X86_OP_IMM:
                e("{ uint16_t v_ = %s; esp -= 2; M16(esp) = v_; }" % v)
            else:
                if ops[0].type == x86.X86_OP_IMM:
                    v = "0x%Xu" % (ops[0].imm & 0xFFFFFFFF)
                e("{ uint32_t v_ = %s; esp -= 4; M32(esp) = v_; }" % v)
        elif mn == "pop":
            if ops[0].type == x86.X86_OP_REG and i.reg_name(ops[0].reg) == "esp":
                e("esp = M32(esp);")
            else:
                e("{ uint32_t v_ = M32(esp); esp += 4; %s }" % self.set(i, ops[0], "v_"))
        elif mn in ("add", "sub", "adc", "sbb", "cmp"):
            n = BITS[ops[0].size]
            lf = self._lf
            if mn == "cmp":
                if lf == 0 and not MEMORDER:
                    return []
                a, bb = self.get(i, ops[0]), self.get(i, ops[1], ops[0].size)
                if lf == FZ:
                    e("f.zf = (%s == %s);" % (a, bb))
                elif lf == FC:
                    e("f.cf = (%s < %s);" % (a, bb))
                elif lf == (FC | FZ):
                    T = UT[ops[0].size]
                    e("{ %s a_ = %s, b_ = %s; f.cf = a_ < b_; f.zf = a_ == b_; }" % (T, a, bb))
                elif (lf & FP) == 0:
                    e("(void)sub%d_np(%s, %s, &f);" % (n, a, bb))
                else:
                    e("(void)sub%d(%s, %s, &f);" % (n, a, bb))
            elif mn in ("add", "sub"):
                a, bb = self.get(i, ops[0]), self.get(i, ops[1], ops[0].size)
                opch = "+" if mn == "add" else "-"
                T = UT[ops[0].size]
                if lf == 0:
                    e(self.set(i, ops[0], "(%s)(%s %s %s)" % (T, a, opch, bb)))
                elif lf == FZ:
                    e("{ %s r_ = (%s)(%s %s %s); f.zf = r_ == 0; %s }" % (T, T, a, opch, bb, self.set(i, ops[0], "r_")))
                elif (lf & FP) == 0:
                    e(self.set(i, ops[0], "%s%d_np(%s, %s, &f)" % (mn, n, a, bb)))
                else:
                    e(self.set(i, ops[0], "%s%d(%s, %s, &f)" % (mn, n, a, bb)))
            else:
                suf = "_np" if (lf & FP) == 0 else ""
                r = "%s%d%s(%s, %s, &f)" % (mn, n, suf, self.get(i, ops[0]), self.get(i, ops[1], ops[0].size))
                e(self.set(i, ops[0], r))
        elif mn in ("and", "or", "xor", "test"):
            n = BITS[ops[0].size]
            lf = self._lf
            opc = {"and": "&", "test": "&", "or": "|", "xor": "^"}[mn]
            T = UT[ops[0].size]
            if mn == "xor" and ops[1].type == ops[0].type == x86.X86_OP_REG and ops[0].reg == ops[1].reg:
                if lf == 0:
                    e(self.set(i, ops[0], "0"))
                elif (lf & FP) == 0:
                    e(self.set(i, ops[0], "logic%d_np(0, &f)" % n))
                else:
                    e(self.set(i, ops[0], "logic%d(0, &f)" % n))
            elif mn == "test":
                if lf == 0 and not MEMORDER:
                    return []
                expr = "(%s)(%s & %s)" % (T, self.get(i, ops[0]), self.get(i, ops[1], ops[0].size))
                if lf == FZ:
                    e("f.zf = (%s == 0);" % expr)
                elif lf == FS:
                    e("f.sf = ((%s)%s < 0);" % (ST_[ops[0].size], expr))
                elif lf == (FZ | FS):
                    e("{ %s r_ = %s; f.zf = r_ == 0; f.sf = (%s)r_ < 0; }" % (T, expr, ST_[ops[0].size]))
                elif (lf & FP) == 0:
                    e("(void)logic%d_np(%s, &f);" % (n, expr))
                else:
                    e("(void)logic%d(%s, &f);" % (n, expr))
            else:
                expr = "(%s)(%s %s %s)" % (T, self.get(i, ops[0]), opc, self.get(i, ops[1], ops[0].size))
                if lf == 0:
                    e(self.set(i, ops[0], expr))
                elif lf == FZ:
                    e("{ %s r_ = %s; f.zf = r_ == 0; %s }" % (T, expr, self.set(i, ops[0], "r_")))
                elif (lf & FP) == 0:
                    e(self.set(i, ops[0], "logic%d_np(%s, &f)" % (n, expr)))
                else:
                    e(self.set(i, ops[0], "logic%d(%s, &f)" % (n, expr)))
        elif mn in ("inc", "dec", "neg"):
            n = BITS[ops[0].size]
            T = UT[ops[0].size]
            lf = self._lf
            written = (FZ | FS | FO | FP) if mn in ("inc", "dec") else FALL
            active_lf = lf & written
            if active_lf == 0:
                if mn == "inc":
                    e(self.set(i, ops[0], "(%s)(%s + 1)" % (T, self.get(i, ops[0]))))
                elif mn == "dec":
                    e(self.set(i, ops[0], "(%s)(%s - 1)" % (T, self.get(i, ops[0]))))
                else:
                    e(self.set(i, ops[0], "(%s)(0 - %s)" % (T, self.get(i, ops[0]))))
            elif active_lf == FZ:
                expr = "(%s)(%s + 1)" % (T, self.get(i, ops[0])) if mn == "inc" else \
                       "(%s)(%s - 1)" % (T, self.get(i, ops[0])) if mn == "dec" else \
                       "(%s)(0 - %s)" % (T, self.get(i, ops[0]))
                e("{ %s r_ = %s; f.zf = r_ == 0; %s }" % (T, expr, self.set(i, ops[0], "r_")))
            elif (active_lf & FP) == 0:
                e(self.set(i, ops[0], "%s%d_np(%s, &f)" % (mn, n, self.get(i, ops[0]))))
            else:
                e(self.set(i, ops[0], "%s%d(%s, &f)" % (mn, n, self.get(i, ops[0]))))
        elif mn == "not":
            e(self.set(i, ops[0], "~%s" % self.get(i, ops[0])))
        elif mn in ("shl", "sal", "shr", "sar", "rol", "ror", "rcl", "rcr"):
            n = BITS[ops[0].size]
            T = UT[ops[0].size]
            cnt = self.get(i, ops[1], 1) if len(ops) > 1 else "1"
            fn = "shl" if mn == "sal" else mn
            lf = self._lf
            if fn in ("shl", "shr", "sar") and lf == 0:
                if len(ops) == 1 or ops[1].type == x86.X86_OP_IMM:
                    cval = 1 if len(ops) == 1 else (ops[1].imm & 31)
                    if cval == 0:
                        return []
                    if cval < n:
                        if fn == "shl":
                            e(self.set(i, ops[0], "(%s)(%s << %d)" % (T, self.get(i, ops[0]), cval)))
                        elif fn == "shr":
                            e(self.set(i, ops[0], "(%s)(%s >> %d)" % (T, self.get(i, ops[0]), cval)))
                        else:
                            e(self.set(i, ops[0], "(%s)((%s)%s >> %d)" % (T, ST_[ops[0].size], self.get(i, ops[0]), cval)))
                        return o
                e(self.set(i, ops[0], "%s%d_nf(%s, %s)" % (fn, n, self.get(i, ops[0]), cnt)))
            elif fn in ("rol", "ror") and (lf & (FC | FO)) == 0:
                e(self.set(i, ops[0], "%s%d_nf(%s, %s)" % (fn, n, self.get(i, ops[0]), cnt)))
            elif fn in ("shl", "shr", "sar") and (lf & FP) == 0:
                e(self.set(i, ops[0], "%s%d_np(%s, %s, &f)" % (fn, n, self.get(i, ops[0]), cnt)))
            else:
                e(self.set(i, ops[0], "%s%d(%s, %s, &f)" % (fn, n, self.get(i, ops[0]), cnt)))
        elif mn in ("shld", "shrd"):
            if ops[0].size != 4:
                raise Unsupported(mn + "16")
            if self._lf == 0:
                e(self.set(i, ops[0], "%s32_nf(%s, %s, %s)" % (mn, self.get(i, ops[0]), self.get(i, ops[1]),
                                                               self.get(i, ops[2], 1))))
            else:
                e(self.set(i, ops[0], "%s32(%s, %s, %s, &f)" % (mn, self.get(i, ops[0]), self.get(i, ops[1]),
                                                                self.get(i, ops[2], 1))))
        elif mn == "imul":
            need_cfof = (self._lf & (FC | FO)) != 0
            if len(ops) == 1:
                s = ops[0].size
                if s == 4:
                    fl = " f.cf = f.of = r_ != (int32_t)r_;" if need_cfof else ""
                    e("{ int64_t r_ = (int64_t)(int32_t)eax * (int32_t)%s; eax = (uint32_t)r_; "
                      "edx = (uint32_t)(r_ >> 32);%s }" % (self.get(i, ops[0]), fl))
                elif s == 2:
                    fl = " f.cf = f.of = r_ != (int16_t)r_;" if need_cfof else ""
                    e("{ int32_t r_ = (int16_t)eax * (int16_t)%s; %s %s%s }" % (
                        self.get(i, ops[0]), self.reg_set("ax", "r_"), self.reg_set("dx", "r_ >> 16"), fl))
                else:
                    fl = " f.cf = f.of = r_ != (int8_t)r_;" if need_cfof else ""
                    e("{ int32_t r_ = (int8_t)eax * (int8_t)%s; %s%s }" % (
                        self.get(i, ops[0]), self.reg_set("ax", "r_"), fl))
            else:
                a, bb = (ops[0], ops[1]) if len(ops) == 2 else (ops[1], ops[2])
                s = ops[0].size
                if not need_cfof:
                    e(self.set(i, ops[0], "(%s)((%s)%s * (%s)%s)" % (
                        UT[s], ST_[s], self.get(i, a), ST_[s], self.get(i, bb, s))))
                else:
                    e("{ int64_t r_ = (int64_t)(%s)%s * (%s)%s; %s f.cf = f.of = r_ != (%s)r_; }" % (
                        ST_[s], self.get(i, a), ST_[s], self.get(i, bb, s), self.set(i, ops[0], "r_"), ST_[s]))
        elif mn == "mul":
            need_cfof = (self._lf & (FC | FO)) != 0
            s = ops[0].size
            if s == 4:
                fl = " f.cf = f.of = edx != 0;" if need_cfof else ""
                e("{ uint64_t r_ = (uint64_t)eax * %s; eax = (uint32_t)r_; edx = (uint32_t)(r_ >> 32);%s }" % (
                    self.get(i, ops[0]), fl))
            elif s == 2:
                fl = " f.cf = f.of = (r_ >> 16) != 0;" if need_cfof else ""
                e("{ uint32_t r_ = (uint16_t)eax * (uint32_t)%s; %s %s%s }" % (
                    self.get(i, ops[0]), self.reg_set("ax", "r_"), self.reg_set("dx", "r_ >> 16"), fl))
            else:
                fl = " f.cf = f.of = (r_ >> 8) != 0;" if need_cfof else ""
                e("{ uint32_t r_ = (uint8_t)eax * (uint32_t)%s; %s%s }" % (
                    self.get(i, ops[0]), self.reg_set("ax", "r_"), fl))
        elif mn in ("div", "idiv"):
            s = ops[0].size
            v = self.get(i, ops[0])
            if s == 4:
                if mn == "div":
                    e("{ uint64_t n_ = ((uint64_t)edx << 32) | eax; uint32_t d_ = %s; "
                      "eax = (uint32_t)(n_ / d_); edx = (uint32_t)(n_ %% d_); }" % v)
                else:
                    e("{ int64_t n_ = (int64_t)(((uint64_t)edx << 32) | eax); int32_t d_ = (int32_t)%s; "
                      "eax = (uint32_t)(int32_t)(n_ / d_); edx = (uint32_t)(int32_t)(n_ %% d_); }" % v)
            elif s == 2:
                t, st = ("uint32_t", "uint16_t") if mn == "div" else ("int32_t", "int16_t")
                e("{ %s n_ = (%s)((((uint32_t)(uint16_t)edx) << 16) | (uint16_t)eax); %s d_ = (%s)%s; %s %s }" % (
                    t, t, t, st, v, self.reg_set("ax", "n_ / d_"), self.reg_set("dx", "n_ % d_")))
            else:
                t, st = ("uint32_t", "uint8_t") if mn == "div" else ("int32_t", "int8_t")
                e("{ %s n_ = (%s)(%s)(uint16_t)eax; %s d_ = (%s)%s; %s %s }" % (
                    t, t, "uint16_t" if mn == "div" else "int16_t", t, st, v,
                    self.reg_set("al", "n_ / d_"), self.reg_set("ah", "n_ % d_")))
        elif mn == "cdq":
            e("edx = (uint32_t)((int32_t)eax >> 31);")
        elif mn == "cwde":
            e("eax = (uint32_t)(int32_t)(int16_t)eax;")
        elif mn == "cbw":
            e(self.reg_set("ax", "(int16_t)(int8_t)eax"))
        elif mn == "cwd":
            e(self.reg_set("dx", "(uint16_t)((int16_t)eax >> 15)"))
        elif mn == "bswap":
            e(self.set(i, ops[0], "__builtin_bswap32(%s)" % self.get(i, ops[0])))
        elif mn == "pause":
            e("PAUSE_HINT();")
        elif mn == "cmpxchg":
            n, T = BITS[ops[0].size], UT[ops[0].size]
            acc = {1: "al", 2: "ax", 4: "eax"}[ops[0].size]
            src = self.get(i, ops[1])
            if ops[0].type == x86.X86_OP_MEM:
                # atomic on the host too (Skyrim's spinlocks / lock-free lists)
                e("{ %s exp_ = (%s)%s; __atomic_compare_exchange_n((%s *)(mem_ + %s), &exp_, (%s)%s, 0, "
                  "__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); (void)sub%d((%s)%s, exp_, &f); if (!f.zf) { %s } }" % (
                      T, T, self.reg_get(acc), T, self.addr(i, ops[0]), T, src, n, T, self.reg_get(acc),
                      self.reg_set(acc, "exp_")))
            else:
                d = self.get(i, ops[0])
                e("{ %s d_ = %s; (void)sub%d((%s)%s, d_, &f); if (f.zf) { %s } else { %s } }" % (
                    T, d, n, T, self.reg_get(acc), self.set(i, ops[0], src), self.reg_set(acc, "d_")))
        elif mn == "xadd":
            n, T = BITS[ops[0].size], UT[ops[0].size]
            s = self.get(i, ops[1])
            if ops[0].type == x86.X86_OP_MEM:
                e("{ %s s_ = %s; %s o_ = __atomic_fetch_add((%s *)(mem_ + %s), s_, __ATOMIC_SEQ_CST); "
                  "(void)add%d(o_, s_, &f); %s }" % (T, s, T, T, self.addr(i, ops[0]), n, self.set(i, ops[1], "o_")))
            else:
                e("{ %s d_ = %s, s_ = %s; %s r_ = add%d(d_, s_, &f); %s %s }" % (
                    T, self.get(i, ops[0]), s, T, n, self.set(i, ops[1], "d_"), self.set(i, ops[0], "r_")))
        elif mn == "cmpxchg8b":
            e("{ uint64_t exp_ = ((uint64_t)edx << 32) | eax, des_ = ((uint64_t)ecx << 32) | ebx; "
              "if (__atomic_compare_exchange_n((uint64_t *)(mem_ + %s), &exp_, des_, 0, __ATOMIC_SEQ_CST, "
              "__ATOMIC_SEQ_CST)) f.zf = 1; else { f.zf = 0; eax = (uint32_t)exp_; edx = (uint32_t)(exp_ >> 32); } }"
              % self.addr(i, ops[0]))
        elif mn == "pslldq":
            x = self.xmm(i, ops[0])
            k = ops[1].imm & 0xFF
            e("{ Xmm s_ = %s; for (int k_ = 15; k_ >= 0; k_--) %s.b[k_] = k_ >= %d ? s_.b[k_ - %d] : 0; }" % (x, x, k, k))
        elif mn == "xchg":
            a0, a1 = self.get(i, ops[0]), self.get(i, ops[1])
            e("{ %s t_ = %s; %s %s }" % (UT[ops[0].size], a0, self.set(i, ops[0], a1), self.set(i, ops[1], "t_")))
        elif mn.startswith("set"):
            e(self.set(i, ops[0], self.COND[mn[3:]]))
        elif mn.startswith("cmov"):
            e("if (%s) { %s }" % (self.COND[mn[4:]], self.set(i, ops[0], self.get(i, ops[1]))))
        elif mn in ("bt", "bts", "btr", "btc"):
            if ops[0].type != x86.X86_OP_REG:
                a = self.addr(i, ops[0])
                if ops[1].type == x86.X86_OP_REG:  # bit string addressing
                    r = self.get(i, ops[1], 4)
                    w, b = "(%s + (uint32_t)(((int32_t)%s >> 5) * 4))" % (a, r), "(%s & 31)" % r
                else:
                    w, b = "(%s)" % a, "%d" % (ops[1].imm & 31)
                e("{ uint32_t w_ = %s; f.cf = (M32(w_) >> %s) & 1;" % (w, b))
                if mn == "bts":
                    e("M32(w_) |= 1u << %s;" % b)
                elif mn == "btr":
                    e("M32(w_) &= ~(1u << %s);" % b)
                elif mn == "btc":
                    e("M32(w_) ^= 1u << %s;" % b)
                e("}")
                return o
            v = self.get(i, ops[0])
            bit = "(%s & 31)" % self.get(i, ops[1], 4 if ops[1].type == x86.X86_OP_REG else 1)
            e("f.cf = (%s >> %s) & 1;" % (v, bit))
            if mn == "bts":
                e(self.set(i, ops[0], "%s | (1u << %s)" % (v, bit)))
            elif mn == "btr":
                e(self.set(i, ops[0], "%s & ~(1u << %s)" % (v, bit)))
            elif mn == "btc":
                e(self.set(i, ops[0], "%s ^ (1u << %s)" % (v, bit)))
        elif mn == "pushal":
            e("{ uint32_t s_ = esp; esp -= 32; M32(esp + 28) = eax; M32(esp + 24) = ecx; M32(esp + 20) = edx; "
              "M32(esp + 16) = ebx; M32(esp + 12) = s_; M32(esp + 8) = ebp; M32(esp + 4) = esi; M32(esp) = edi; }")
        elif mn == "popal":
            e("edi = M32(esp); esi = M32(esp + 4); ebp = M32(esp + 8); ebx = M32(esp + 16); edx = M32(esp + 20); "
              "ecx = M32(esp + 24); eax = M32(esp + 28); esp += 32;")
        elif mn == "xlatb":
            e(self.reg_set("al", "M8(ebx + (uint8_t)eax)"))
        elif mn == "leave":
            e("esp = ebp; ebp = M32(esp); esp += 4;")
        elif mn == "clc":
            e("f.cf = 0;")
        elif mn == "stc":
            e("f.cf = 1;")
        elif mn == "cmc":
            e("f.cf = !f.cf;")
        elif mn == "cld":
            e("c->df = 0;")
        elif mn == "std":
            e("c->df = 1;")
        elif mn == "sahf":
            e("{ uint32_t h_ = (eax >> 8) & 0xFF; f.cf = h_ & 1; f.pf = (h_ >> 2) & 1; f.zf = (h_ >> 6) & 1; "
              "f.sf = (h_ >> 7) & 1; }")
        elif mn == "lahf":
            e(self.reg_set("ah", "(f.cf | 2 | (f.pf << 2) | (f.zf << 6) | (f.sf << 7))"))
        elif mn == "pushfd":
            e("esp -= 4; M32(esp) = f.cf | 2 | (f.pf << 2) | (f.zf << 6) | (f.sf << 7) | (c->df << 10) | "
              "(f.of << 11) | 0x200 | c->eflags_hi;")
        elif mn == "popfd":
            e("{ uint32_t v_ = M32(esp); esp += 4; f.cf = v_ & 1; f.pf = (v_ >> 2) & 1; f.zf = (v_ >> 6) & 1; "
              "f.sf = (v_ >> 7) & 1; c->df = (v_ >> 10) & 1; f.of = (v_ >> 11) & 1; "
              "c->eflags_hi = v_ & 0x00200000u; }")
        elif mn == "cpuid":
            e("{ uint32_t a_ = eax, b_ = ebx, c_ = ecx, d_ = edx; rt_cpuid(c, &a_, &b_, &c_, &d_); eax = a_; ebx = b_; ecx = c_; edx = d_; }")
        elif mn == "rdtsc":
            e("{ uint64_t t_ = rt_cntvct_inline(); eax = (uint32_t)t_; edx = (uint32_t)(t_ >> 32); }")
        elif mn == "int3":
            e("%s rt_int3(c, 0x%Xu);" % (SPILL_H, i.address))
        elif mn == "int":
            e("%s rt_unimpl(c, 0x%Xu, \"int\");" % (SPILL_H, i.address))
        elif mn.split()[-1] in ("movsb", "movsw", "movsd", "stosb", "stosw", "stosd", "lodsb", "lodsd",
                                "cmpsb", "cmpsd", "cmpsw", "scasb", "scasd", "scasw", "lodsw") and \
                not (mn.endswith("movsd") and ops and ops[0].type == x86.X86_OP_REG):
            o.extend(self.lift_string(i))
        elif mn in ("loop", "jecxz"):
            raise Unsupported(mn)  # handled as terminators
        else:
            o.extend(self.lift_sse(i))
        return o

    def lift_string(self, i):
        mn = i.mnemonic.split()
        rep = mn[0] if len(mn) > 1 else None
        op = mn[-1]
        size = {"b": 1, "w": 2, "d": 4}[op[-1]]
        kind = op[:-1]
        T = UT[size]
        M = {1: "M8", 2: "M16", 4: "M32"}[size]
        step = "(c->df ? -%d : %d)" % (size, size)
        if kind == "movs":
            body = "%s(edi) = %s(esi); esi += %s; edi += %s;" % (M, M, step, step)
        elif kind == "stos":
            body = "%s(edi) = (%s)eax; edi += %s;" % (M, T, step)
        elif kind == "lods":
            body = "%s esi += %s;" % (self.reg_set({1: "al", 2: "ax", 4: "eax"}[size], M + "(esi)"), step)
        elif kind == "cmps":
            body = "(void)sub%d(%s(esi), %s(edi), &f); esi += %s; edi += %s;" % (8 * size, M, M, step, step)
        elif kind == "scas":
            body = "(void)sub%d((%s)eax, %s(edi), &f); edi += %s;" % (8 * size, T, M, step)
        else:
            raise Unsupported(op)
        if not rep:
            return [body]
        if kind in ("movs", "stos") and rep == "rep":
            if kind == "movs" and size == 4:
                return ["if (!c->df) { rt_movsd(mem_, ecx, edi, esi); edi += ecx * 4; esi += ecx * 4; ecx = 0; } "
                        "else while (ecx) { %s ecx--; }" % body]
            if kind == "movs" and size == 1:
                return ["if (!c->df) { rt_movsb(mem_, ecx, edi, esi); edi += ecx; esi += ecx; ecx = 0; } "
                        "else while (ecx) { %s ecx--; }" % body]
            if kind == "stos" and size == 1:
                return ["if (!c->df) { if (ecx) { memset(mem_ + edi, (uint8_t)eax, ecx); edi += ecx; ecx = 0; } } "
                        "else while (ecx) { %s ecx--; }" % body]
            if kind == "stos" and size == 4:
                return ["if (!c->df) { rt_stosd(mem_, ecx, edi, eax); edi += ecx * 4; ecx = 0; } "
                        "else while (ecx) { %s ecx--; }" % body]
            return ["while (ecx) { %s ecx--; }" % body]
        if rep in ("repe", "repz", "rep"):
            return ["while (ecx) { %s ecx--; if (!f.zf) break; }" % body]
        return ["while (ecx) { %s ecx--; if (f.zf) break; }" % body]

    # ---------------- x87 ----------------
    @staticmethod
    def x87_bytes(i):
        b = i.bytes
        k = 0
        while k < len(b) and b[k] in (0x9B, 0x66, 0xF2, 0xF3, 0x2E, 0x3E, 0x26, 0x36, 0x64, 0x65):
            k += 1
        if k < len(b) and 0xD8 <= b[k] <= 0xDF:
            return (b[k], b[k + 1])
        return None

    @staticmethod
    def x87_spec(op, modrm):
        """Returns (ssa_ok, min_depth, delta) for an x87 opcode."""
        mod = modrm >> 6
        reg = (modrm >> 3) & 7
        rm = modrm & 7
        if mod != 3:
            if op in (0xD8, 0xDC, 0xDA, 0xDE):
                return (True, 1, -1 if reg == 3 else 0)
            if op == 0xD9:
                if reg == 0:
                    return (True, 0, 1)
                if reg == 2:
                    return (True, 1, 0)
                if reg == 3:
                    return (True, 1, -1)
                if reg in (5, 7):
                    return (True, 0, 0)
                return (False, 0, 0)
            if op == 0xDB:
                if reg in (0, 5):
                    return (True, 0, 1)
                if reg in (1, 3, 7):
                    return (True, 1, -1)
                if reg == 2:
                    return (True, 1, 0)
                return (False, 0, 0)
            if op == 0xDD:
                if reg == 0:
                    return (True, 0, 1)
                if reg in (1, 3):
                    return (True, 1, -1)
                if reg == 2:
                    return (True, 1, 0)
                if reg == 7:
                    return (True, 0, 0)
                return (False, 0, 0)
            if op == 0xDF:
                if reg in (0, 5):
                    return (True, 0, 1)
                if reg in (1, 3, 7):
                    return (True, 1, -1)
                if reg == 2:
                    return (True, 1, 0)
                return (False, 0, 0)
            return (False, 0, 0)
        if op == 0xD8:
            return (True, max(1, rm + 1), -1 if reg == 3 else 0)
        if op == 0xD9:
            if reg == 0:
                return (True, rm + 1, 1)
            if reg == 1:
                return (True, max(1, rm + 1), 0)
            if modrm == 0xD0:
                return (True, 0, 0)
            if modrm in (0xE0, 0xE1, 0xE4, 0xF0, 0xFA, 0xFC, 0xFE, 0xFF):
                return (True, 1, 0)
            if modrm in (0xE8, 0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE):
                return (True, 0, 1)
            if modrm in (0xF1, 0xF3, 0xF9):
                return (True, 2, -1)
            if modrm in (0xF2, 0xFB):
                return (True, 1, 1)
            if modrm == 0xFD:
                return (True, 2, 0)
            return (False, 0, 0)
        if op == 0xDA:
            if modrm == 0xE9:
                return (True, 2, -2)
            if reg in (0, 1, 2, 3):
                return (True, max(1, rm + 1), 0)
            return (False, 0, 0)
        if op == 0xDB:
            if modrm == 0xE2:
                return (True, 0, 0)
            if reg in (0, 1, 2, 3, 5, 6):
                return (True, max(1, rm + 1), 0)
            return (False, 0, 0)
        if op == 0xDC:
            return (True, max(1, rm + 1), -1 if reg == 3 else 0)
        if op == 0xDD:
            if reg == 0:
                return (True, 0, 0)
            if reg in (2, 4):
                return (True, max(1, rm + 1), 0)
            if reg in (3, 5):
                return (True, max(1, rm + 1), -1)
            return (False, 0, 0)
        if op == 0xDE:
            if modrm == 0xD9:
                return (True, 2, -2)
            if reg in (0, 1, 4, 5, 6, 7):
                return (True, max(1, rm + 1), -1)
            return (False, 0, 0)
        if op == 0xDF:
            if modrm == 0xE0:
                return (True, 0, 0)
            if reg in (5, 6):
                return (True, max(1, rm + 1), -1)
            if reg == 0:
                return (True, 1, -1)
            return (False, 0, 0)
        return (False, 0, 0)

    def find_x87_windows(self, insns):
        """Find maximal basic-block-local balanced x87 SSA windows (0->...->0, or 0->...->1 before ret)."""
        n = len(insns)
        windows = {}  # start_k -> (end_k, flush_ret)
        k = 0
        while k < n:
            xb = self.x87_bytes(insns[k])
            if xb is None:
                k += 1
                continue
            ok, md_, dl = self.x87_spec(xb[0], xb[1])
            if not (ok and md_ == 0 and dl > 0):
                k += 1
                continue
            depth = 0
            last_zero = None
            flush_ret_end = None
            for j in range(k, n):
                ij = insns[j]
                if self.is_term(ij):
                    if x86.X86_GRP_RET in ij.groups and depth == 1 and j > k:
                        flush_ret_end = j - 1
                    break
                mn = ij.mnemonic
                if mn in ("emms", "femms", "int", "int3") or any(
                        op.type == x86.X86_OP_REG and x86.X86_REG_MM0 <= op.reg <= x86.X86_REG_MM7
                        for op in ij.operands):
                    break
                xbj = self.x87_bytes(ij)
                if xbj is not None:
                    okj, mdj, dlj = self.x87_spec(xbj[0], xbj[1])
                    if not okj or depth < mdj or depth + dlj > 8 or depth + dlj < 0:
                        break
                    depth += dlj
                    if depth == 0:
                        last_zero = j
            if flush_ret_end is not None:
                windows[k] = (flush_ret_end, True)
                k = flush_ret_end + 1
            elif last_zero is not None:
                windows[k] = (last_zero, False)
                k = last_zero + 1
            else:
                k += 1
        return windows

    def lift_x87(self, i, op, modrm):
        mod = modrm >> 6
        reg = (modrm >> 3) & 7
        rm = modrm & 7
        o = []
        e = o.append
        ssa = self._xst_d is not None
        if ssa:
            self.x87_ssa_ops += 1

        def st(idx):
            return ("xst_%d" % (self._xst_d - 1 - idx)) if ssa else ("ST(%d)" % idx)

        def push_expr(val):
            if ssa:
                r = "xst_%d = %s;" % (self._xst_d, val)
                self._xst_d += 1
                if self._xst_d > self.max_xst:
                    self.max_xst = self._xst_d
                return r
            return "fpush(c, %s);" % val

        def pop_stmt():
            if ssa:
                self._xst_d -= 1
                return ""
            return " fpop(c);"

        def fstat_expr():
            return ("fstatus_d(c, %du)" % self._xst_d) if ssa else "fstatus(c)"

        s0 = st(0) if (not ssa or self._xst_d >= 1) else None
        ARITH = {0: "%s + %s", 1: "%s * %s", 4: "%s - %s", 5: "%s - %s", 6: "%s / %s", 7: "%s / %s"}

        def arith_rhs(reg_, a_, b_):
            if reg_ in (5, 7):
                return ARITH[reg_] % (b_, a_)
            return ARITH[reg_] % (a_, b_)

        if mod != 3:
            memop = next(x for x in i.operands if x.type == x86.X86_OP_MEM)
            a = self.addr(i, memop)
            if op in (0xD8, 0xDC, 0xDA, 0xDE):
                src = {0xD8: "(double)MF32(%s)", 0xDC: "MF64(%s)", 0xDA: "(double)(int32_t)M32(%s)",
                       0xDE: "(double)(int16_t)M16(%s)"}[op] % a
                if reg in ARITH:
                    e("%s = %s;" % (s0, arith_rhs(reg, s0, src)))
                elif reg == 2:
                    e("fcompare(c, %s, %s);" % (s0, src))
                else:
                    e("fcompare(c, %s, %s);%s" % (s0, src, pop_stmt()))
            elif op == 0xD9:
                if reg == 0:
                    e(push_expr("(double)MF32(%s)" % a))
                elif reg == 2:
                    e("MF32(%s) = (float)%s;" % (a, s0))
                elif reg == 3:
                    e("MF32(%s) = (float)%s;%s" % (a, s0, pop_stmt()))
                elif reg == 4:
                    e("fpu_env(c, %s, 1);" % a)
                elif reg == 5:
                    e("c->fpu_cw = M16(%s);" % a)
                elif reg == 6:
                    e("fpu_env(c, %s, 0);" % a)
                elif reg == 7:
                    e("M16(%s) = c->fpu_cw;" % a)
                else:
                    raise Unsupported("d9 /%d" % reg)
            elif op == 0xDB:
                if reg == 0:
                    e(push_expr("(double)(int32_t)M32(%s)" % a))
                elif reg == 1:
                    e("M32(%s) = (uint32_t)fistt32(%s);%s" % (a, s0, pop_stmt()))
                elif reg == 2:
                    e("M32(%s) = (uint32_t)fist32(c, %s);" % (a, s0))
                elif reg == 3:
                    e("M32(%s) = (uint32_t)fist32(c, %s);%s" % (a, s0, pop_stmt()))
                elif reg == 5:
                    e(push_expr("f80_load(%s)" % a))
                elif reg == 7:
                    e("f80_store(%s, %s);%s" % (a, s0, pop_stmt()))
                else:
                    raise Unsupported("db /%d" % reg)
            elif op == 0xDD:
                if reg == 0:
                    e(push_expr("MF64(%s)" % a))
                elif reg == 1:
                    e("M64(%s) = (uint64_t)fistt64(%s);%s" % (a, s0, pop_stmt()))
                elif reg == 2:
                    e("MF64(%s) = %s;" % (a, s0))
                elif reg == 3:
                    e("MF64(%s) = %s;%s" % (a, s0, pop_stmt()))
                elif reg == 4:
                    e("fpu_env(c, %s, 3);" % a)
                elif reg == 6:
                    e("fpu_env(c, %s, 2);" % a)
                elif reg == 7:
                    e("M16(%s) = %s;" % (a, fstat_expr()))
                else:
                    raise Unsupported("dd /%d" % reg)
            elif op == 0xDF:
                if reg == 0:
                    e(push_expr("(double)(int16_t)M16(%s)" % a))
                elif reg == 1:
                    e("M16(%s) = (uint16_t)fistt16(%s);%s" % (a, s0, pop_stmt()))
                elif reg == 2:
                    e("M16(%s) = (uint16_t)fist16(c, %s);" % (a, s0))
                elif reg == 3:
                    e("M16(%s) = (uint16_t)fist16(c, %s);%s" % (a, s0, pop_stmt()))
                elif reg == 5:
                    e(push_expr("(double)(int64_t)M64(%s)" % a))
                elif reg == 7:
                    e("M64(%s) = (uint64_t)fist64(c, %s);%s" % (a, s0, pop_stmt()))
                else:
                    raise Unsupported("df /%d" % reg)
            return o
        # register forms
        s = st(rm) if (not ssa or self._xst_d > rm) else None
        if op == 0xD8:
            if reg in ARITH:
                e("%s = %s;" % (s0, arith_rhs(reg, s0, s)))
            elif reg == 2:
                e("fcompare(c, %s, %s);" % (s0, s))
            else:
                e("fcompare(c, %s, %s);%s" % (s0, s, pop_stmt()))
        elif op == 0xD9:
            if reg == 0:
                if ssa:
                    e(push_expr(s))
                else:
                    e("{ double v_ = %s; %s }" % (s, push_expr("v_")))
            elif reg == 1:
                if rm != 0:
                    e("{ double v_ = %s; %s = %s; %s = v_; }" % (s0, s0, s, s))
            elif modrm == 0xD0:
                pass
            elif modrm == 0xE0:
                e("%s = -%s;" % (s0, s0))
            elif modrm == 0xE1:
                e("%s = fabs(%s);" % (s0, s0))
            elif modrm == 0xE4:
                e("fcompare(c, %s, 0.0);" % s0)
            elif modrm == 0xE5:
                e("fxam(c);")
            elif modrm in (0xE8, 0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE):
                CVAL = {0xE8: "1.0", 0xE9: "3.321928094887362347870", 0xEA: "1.442695040888963407360",
                        0xEB: "M_PI", 0xEC: "0.301029995663981195214", 0xED: "M_LN2", 0xEE: "0.0"}
                e(push_expr(CVAL[modrm]))
            elif modrm == 0xF0:
                e("%s = exp2(%s) - 1.0;" % (s0, s0))
            elif modrm == 0xF1:
                s1 = st(1)
                e("%s = %s * log2(%s);%s" % (s1, s1, s0, pop_stmt()))
            elif modrm == 0xF2:
                e("%s = tan(%s); %s c->c2 = 0;" % (s0, s0, push_expr("1.0")))
            elif modrm == 0xF3:
                s1 = st(1)
                e("%s = atan2(%s, %s);%s" % (s1, s1, s0, pop_stmt()))
            elif modrm == 0xF5:
                e("fprem(c, 1);")
            elif modrm == 0xF6:
                e("c->top = (c->top - 1) & 7;")
            elif modrm == 0xF7:
                e("c->top = (c->top + 1) & 7;")
            elif modrm == 0xF8:
                e("fprem(c, 0);")
            elif modrm == 0xF9:
                s1 = st(1)
                e("%s = %s * log2(%s + 1.0);%s" % (s1, s1, s0, pop_stmt()))
            elif modrm == 0xFA:
                e("%s = sqrt(%s);" % (s0, s0))
            elif modrm == 0xFB:
                e("{ double v_ = %s; %s = sin(v_); %s c->c2 = 0; }" % (s0, s0, push_expr("cos(v_)")))
            elif modrm == 0xFC:
                e("%s = fround(c, %s);" % (s0, s0))
            elif modrm == 0xFD:
                s1 = st(1)
                e("%s = ldexp(%s, (int)trunc(%s));" % (s0, s0, s1))
            elif modrm == 0xFE:
                e("%s = sin(%s); c->c2 = 0;" % (s0, s0))
            elif modrm == 0xFF:
                e("%s = cos(%s); c->c2 = 0;" % (s0, s0))
            else:
                raise Unsupported("d9 %02x" % modrm)
        elif op == 0xDA:
            if modrm == 0xE9:
                s1 = st(1)
                e("fcompare(c, %s, %s);%s%s" % (s0, s1, pop_stmt(), pop_stmt()))
            elif reg in (0, 1, 2, 3):
                cond = ["f.cf", "f.zf", "(f.cf || f.zf)", "f.pf"][reg]
                e("if (%s) %s = %s;" % (cond, s0, s))
            else:
                raise Unsupported("da %02x" % modrm)
        elif op == 0xDB:
            if modrm == 0xE2:
                e("c->c0 = c->c1 = c->c2 = c->c3 = 0;")
            elif modrm == 0xE3:
                e("c->top = 0; c->fpu_cw = 0x37F; c->c0 = c->c1 = c->c2 = c->c3 = 0;")
            elif reg in (0, 1, 2, 3):
                cond = ["!f.cf", "!f.zf", "(!f.cf && !f.zf)", "!f.pf"][reg]
                e("if (%s) %s = %s;" % (cond, s0, s))
            elif reg in (5, 6):
                e("{ double a_ = %s, b_ = %s; if (a_ != a_ || b_ != b_) { f.zf = f.pf = f.cf = 1; } "
                  "else { f.zf = a_ == b_; f.pf = 0; f.cf = a_ < b_; } f.of = f.sf = 0; }" % (s0, s))
            else:
                raise Unsupported("db %02x" % modrm)
        elif op == 0xDC:
            DC = {0: "%s = %s + %s;", 1: "%s = %s * %s;", 4: "%s = %s - %s;", 5: "%s = %s - %s;",
                  6: "%s = %s / %s;", 7: "%s = %s / %s;"}
            if reg in DC:
                if reg in (4, 6):
                    e(DC[reg] % (s, s0, s))
                else:
                    e(DC[reg] % (s, s, s0))
            elif reg == 2:
                e("fcompare(c, %s, %s);" % (s0, s))
            else:
                e("fcompare(c, %s, %s);%s" % (s0, s, pop_stmt()))
        elif op == 0xDD:
            if reg == 0:
                pass  # ffree: tag only
            elif reg == 2:
                if rm != 0:
                    e("%s = %s;" % (s, s0))
            elif reg == 3:
                if ssa and rm == 0:
                    pop_stmt()
                else:
                    e("%s = %s;%s" % (s, s0, pop_stmt()))
            elif reg == 4:
                e("fcompare(c, %s, %s);" % (s0, s))
            elif reg == 5:
                e("fcompare(c, %s, %s);%s" % (s0, s, pop_stmt()))
            else:
                raise Unsupported("dd %02x" % modrm)
        elif op == 0xDE:
            DE = {0: "%s = %s + %s;", 1: "%s = %s * %s;", 4: "%s = %s - %s;", 5: "%s = %s - %s;",
                  6: "%s = %s / %s;", 7: "%s = %s / %s;"}
            if modrm == 0xD9:
                s1 = st(1)
                e("fcompare(c, %s, %s);%s%s" % (s0, s1, pop_stmt(), pop_stmt()))
            elif reg in DE:
                if reg in (4, 6):
                    e((DE[reg] % (s, s0, s)) + pop_stmt())
                else:
                    e((DE[reg] % (s, s, s0)) + pop_stmt())
            else:
                raise Unsupported("de %02x" % modrm)
        elif op == 0xDF:
            if modrm == 0xE0:
                e(self.reg_set("ax", fstat_expr()))
            elif reg in (5, 6):
                e("{ double a_ = %s, b_ = %s; if (a_ != a_ || b_ != b_) { f.zf = f.pf = f.cf = 1; } "
                  "else { f.zf = a_ == b_; f.pf = 0; f.cf = a_ < b_; } f.of = f.sf = 0;%s }" % (s0, s, pop_stmt()))
            elif reg == 0:
                if ssa:
                    pop_stmt()
                else:
                    e("fpop(c);")
            else:
                raise Unsupported("df %02x" % modrm)
        return o

    # ---------------- SSE (subset; mostly CRT internals) ----------------
    def xmm(self, i, op):
        k = op.reg - x86.X86_REG_XMM0
        self.used_xmm.add(k)
        return "xmm%d" % k

    def lift_mmx(self, i):
        mn = i.mnemonic
        ops = i.operands
        ismm = lambda op: op.type == x86.X86_OP_REG and x86.X86_REG_MM0 <= op.reg <= x86.X86_REG_MM7
        mmr = lambda op: "c->mm[%d]" % (op.reg - x86.X86_REG_MM0)

        def src64(op):
            if ismm(op):
                return mmr(op)
            if op.type == x86.X86_OP_MEM:
                return "M64(%s)" % self.addr(i, op)
            if op.type == x86.X86_OP_IMM:
                return "(uint64_t)%du" % (op.imm & 0xFF)
            raise Unsupported("mmx src")
        if mn in ("emms", "femms"):
            return ["c->top = 0;"]
        if mn == "movq":
            if ismm(ops[0]):
                return ["%s = %s;" % (mmr(ops[0]), src64(ops[1]))]
            return ["M64(%s) = %s;" % (self.addr(i, ops[0]), mmr(ops[1]))]
        if mn == "movd":
            if ismm(ops[0]):
                return ["%s = (uint64_t)%s;" % (mmr(ops[0]), self.get(i, ops[1], 4))]
            return [self.set(i, ops[0], "(uint32_t)%s" % mmr(ops[1]))]
        if mn in ("pxor", "por", "pand", "pandn"):
            d = mmr(ops[0])
            if mn == "pandn":
                return ["%s = ~%s & %s;" % (d, d, src64(ops[1]))]
            opc = {"pxor": "^", "por": "|", "pand": "&"}[mn]
            return ["%s %s= %s;" % (d, opc, src64(ops[1]))]
        if mn == "movntq":
            return ["M64(%s) = %s;" % (self.addr(i, ops[0]), mmr(ops[1]))]
        if mn in ("psllw", "pslld", "psllq", "psrlw", "psrld", "psrlq", "psraw", "psrad", "paddw", "psubw",
                  "paddsw", "psubsw", "pmulhw", "pmullw", "psubusw", "paddusw", "packuswb", "packsswb",
                  "punpcklbw", "punpckhbw", "punpcklwd", "punpckhwd", "punpckldq", "punpckhdq", "paddb",
                  "psubb", "paddd", "psubd", "paddusb", "psubusb", "pcmpeqb", "pcmpeqw", "pcmpgtw", "pavgb",
                  "pmaddwd", "packssdw"):
            d = mmr(ops[0])
            return ["%s = mmx_%s(%s, %s);" % (d, mn, d, src64(ops[1]))]
        if mn == "cvtpi2ps":  # xmm.f[0..1] = two int32 lanes; upper half unchanged
            x = self.xmm(i, ops[0])
            return ["{ uint64_t s_ = %s; %s.f[0] = (float)(int32_t)(uint32_t)s_; %s.f[1] = (float)(int32_t)(uint32_t)(s_ >> 32); }"
                    % (src64(ops[1]), x, x)]
        if mn in ("cvtps2pi", "cvttps2pi"):
            if ops[1].type == x86.X86_OP_MEM:
                a = self.addr(i, ops[1])
                l0, l1 = "MF32(%s)" % a, "MF32(%s + 4)" % a
            else:
                x = self.xmm(i, ops[1])
                l0, l1 = "%s.f[0]" % x, "%s.f[1]" % x
            cv = "cvt_f2i(nearbyintf" if mn == "cvtps2pi" else "cvt_f2i((float)"
            return ["%s = (uint64_t)(uint32_t)%s(%s)) | (uint64_t)(uint32_t)%s(%s)) << 32;" % (mmr(ops[0]), cv, l0, cv, l1)]
        raise Unsupported("mmx " + mn)

    def lift_sse(self, i):
        mn = i.mnemonic
        ops = i.operands
        o = []
        e = o.append
        if mn in ("emms", "femms") or any(op.type == x86.X86_OP_REG and x86.X86_REG_MM0 <= op.reg <= x86.X86_REG_MM7
                               for op in ops):
            return self.lift_mmx(i)
        if mn in ("prefetchnta", "prefetcht0", "prefetcht1", "prefetcht2", "sfence", "lfence", "mfence"):
            return []
        if mn == "movntps":
            return ["memcpy(mem_ + %s, &%s, 16);" % (self.addr(i, ops[0]), self.xmm(i, ops[1]))]
        if mn == "bsr" or mn == "bsf":
            v = self.get(i, ops[1])
            fn = "31 - __builtin_clz" if mn == "bsr" else "__builtin_ctz"
            return ["{ uint32_t v_ = %s; f.zf = v_ == 0; if (v_) { %s } }" % (v, self.set(i, ops[0], "%s(v_)" % fn))]
        isx = lambda op: op.type == x86.X86_OP_REG and x86.X86_REG_XMM0 <= op.reg <= x86.X86_REG_XMM7

        def src128(op):
            if isx(op):
                return self.xmm(i, op)
            return "(*(XmmU *)(mem_ + %s))" % self.addr(i, op)

        if mn in ("movaps", "movapd", "movdqa", "movups", "movupd", "movdqu"):
            if isx(ops[0]):
                e("%s = %s;" % (self.xmm(i, ops[0]), src128(ops[1])))
            else:
                e("memcpy(mem_ + %s, &%s, 16);" % (self.addr(i, ops[0]), self.xmm(i, ops[1])))
        elif mn in ("movsd", "movq", "movlpd", "movlps") and len(ops) == 2:
            zero = mn in ("movsd", "movq")
            if isx(ops[0]) and isx(ops[1]):
                if mn == "movq":
                    e("%s.q[0] = %s.q[0]; %s.q[1] = 0;" % (self.xmm(i, ops[0]), self.xmm(i, ops[1]),
                                                         self.xmm(i, ops[0])))
                else:
                    e("%s.q[0] = %s.q[0];" % (self.xmm(i, ops[0]), self.xmm(i, ops[1])))
            elif isx(ops[0]):
                e("%s.q[0] = M64(%s);%s" % (self.xmm(i, ops[0]), self.addr(i, ops[1]),
                                            (" %s.q[1] = 0;" % self.xmm(i, ops[0])) if zero else ""))
            else:
                e("M64(%s) = %s.q[0];" % (self.addr(i, ops[0]), self.xmm(i, ops[1])))
        elif mn == "movss":
            if isx(ops[0]) and isx(ops[1]):
                e("%s.u[0] = %s.u[0];" % (self.xmm(i, ops[0]), self.xmm(i, ops[1])))
            elif isx(ops[0]):
                x = self.xmm(i, ops[0])
                e("%s.u[0] = M32(%s); %s.u[1] = %s.u[2] = %s.u[3] = 0;" % (x, self.addr(i, ops[1]), x, x, x))
            else:
                e("M32(%s) = %s.u[0];" % (self.addr(i, ops[0]), self.xmm(i, ops[1])))
        elif mn == "movd":
            if isx(ops[0]):
                x = self.xmm(i, ops[0])
                e("%s.u[0] = %s; %s.u[1] = %s.u[2] = %s.u[3] = 0;" % (x, self.get(i, ops[1]), x, x, x))
            else:
                e(self.set(i, ops[0], "%s.u[0]" % self.xmm(i, ops[1])))
        elif mn in ("addsd", "subsd", "mulsd", "divsd", "addss", "subss", "mulss", "divss"):
            opc = {"add": "+", "sub": "-", "mul": "*", "div": "/"}[mn[:3]]
            fld, sz = ("d", 8) if mn.endswith("sd") else ("f", 4)
            src = ("%s.%s[0]" % (self.xmm(i, ops[1]), fld)) if isx(ops[1]) else \
                ("MF%d(%s)" % (sz * 8, self.addr(i, ops[1])))
            x = self.xmm(i, ops[0])
            e("%s.%s[0] = %s.%s[0] %s %s;" % (x, fld, x, fld, opc, src))
        elif mn in ("sqrtsd", "sqrtss"):
            fld, sz = ("d", 8) if mn.endswith("sd") else ("f", 4)
            src = ("%s.%s[0]" % (self.xmm(i, ops[1]), fld)) if isx(ops[1]) else \
                ("MF%d(%s)" % (sz * 8, self.addr(i, ops[1])))
            e("%s.%s[0] = %s(%s);" % (self.xmm(i, ops[0]), fld, "sqrt" if fld == "d" else "sqrtf", src))
        elif mn in ("addpd", "subpd", "mulpd", "divpd", "addps", "subps", "mulps", "divps"):
            e("sse_%s(&%s, %s);" % (mn, self.xmm(i, ops[0]), src128(ops[1])))
        elif mn in ("andpd", "andps", "pand", "orpd", "orps", "por", "xorpd", "xorps", "pxor", "andnpd",
                    "andnps", "pandn"):
            fn = "sse_andn" if (mn.startswith("andn") or mn == "pandn") else (
                 "sse_and" if "and" in mn else "sse_xor" if "xor" in mn else "sse_or")
            e("%s(&%s, %s);" % (fn, self.xmm(i, ops[0]), src128(ops[1])))
        elif mn in ("cvttsd2si", "cvtsd2si"):
            src = ("%s.d[0]" % self.xmm(i, ops[1])) if isx(ops[1]) else "MF64(%s)" % self.addr(i, ops[1])
            fn = "trunc" if mn == "cvttsd2si" else "nearbyint"
            e(self.set(i, ops[0], "(uint32_t)cvt_d2i(%s(%s))" % (fn, src)))
        elif mn == "cvtsi2sd":
            e("%s.d[0] = (double)(int32_t)%s;" % (self.xmm(i, ops[0]), self.get(i, ops[1])))
        elif mn in ("comisd", "ucomisd"):
            src = ("%s.d[0]" % self.xmm(i, ops[1])) if isx(ops[1]) else "MF64(%s)" % self.addr(i, ops[1])
            e("{ double a_ = %s.d[0], b_ = %s; if (a_ != a_ || b_ != b_) { f.zf = f.pf = f.cf = 1; } "
              "else { f.zf = a_ == b_; f.pf = 0; f.cf = a_ < b_; } f.of = f.sf = 0; }" % (self.xmm(i, ops[0]), src))
        elif mn in ("stmxcsr", "ldmxcsr"):
            a = self.addr(i, ops[0])
            e("M32(%s) = c->mxcsr;" % a if mn == "stmxcsr" else "c->mxcsr = M32(%s);" % a)
        elif mn in ("unpcklpd", "unpckhpd", "movlhps", "movhlps"):
            x = self.xmm(i, ops[0])
            s = src128(ops[1])
            body = {"unpcklpd": "%s.q[1] = s_.q[0];" % x,
                    "unpckhpd": "%s.q[0] = %s.q[1]; %s.q[1] = s_.q[1];" % (x, x, x),
                    "movlhps": "%s.q[1] = s_.q[0];" % x,
                    "movhlps": "%s.q[0] = s_.q[1];" % x}[mn]
            e("{ Xmm s_ = %s; %s }" % (s, body))
        elif mn == "shufps":
            x = self.xmm(i, ops[0])
            imm = ops[2].imm & 0xFF
            e("{ Xmm d_ = %s, s_ = %s; %s.u[0] = d_.u[%d]; %s.u[1] = d_.u[%d]; %s.u[2] = s_.u[%d]; "
              "%s.u[3] = s_.u[%d]; }" % (x, src128(ops[1]), x, imm & 3, x, (imm >> 2) & 3, x, (imm >> 4) & 3,
                                         x, (imm >> 6) & 3))
        elif mn == "pshufd":
            x = self.xmm(i, ops[0])
            imm = ops[2].imm & 0xFF
            e("{ Xmm s_ = %s; %s" % (src128(ops[1]), "".join(
                "%s.u[%d] = s_.u[%d]; " % (x, k, (imm >> (2 * k)) & 3) for k in range(4))) + "}")
        elif mn in ("psrlq", "psllq") and ops[1].type == x86.X86_OP_IMM:
            x = self.xmm(i, ops[0])
            n = ops[1].imm
            sh = ">>" if mn == "psrlq" else "<<"
            if n > 63:
                e("%s.q[0] = %s.q[1] = 0;" % (x, x))
            else:
                e("%s.q[0] %s= %d; %s.q[1] %s= %d;" % (x, sh, n, x, sh, n))
        elif mn == "pextrw":
            e(self.set(i, ops[0], "%s.w[%d]" % (self.xmm(i, ops[1]), ops[2].imm & 7)))
        elif mn == "pinsrw":
            e("%s.w[%d] = (uint16_t)%s;" % (self.xmm(i, ops[0]), ops[2].imm & 7, self.get(i, ops[1], 2)))
        elif mn == "cvtdq2pd":
            x = self.xmm(i, ops[0])
            e("{ Xmm s_ = %s; %s.d[0] = s_.i[0]; %s.d[1] = s_.i[1]; }" % (src128(ops[1]), x, x))
        elif mn in ("psubd", "paddq", "psubq", "pcmpeqd", "pcmpgtd"):
            e("sse_%s(&%s, %s);" % (mn, self.xmm(i, ops[0]), src128(ops[1])))
        elif mn == "pmovmskb":
            e(self.set(i, ops[0], "sse_pmovmskb(%s)" % self.xmm(i, ops[1])))
        elif mn in ("movhps", "movhpd"):
            if isx(ops[0]):
                e("%s.q[1] = M64(%s);" % (self.xmm(i, ops[0]), self.addr(i, ops[1])))
            else:
                e("M64(%s) = %s.q[1];" % (self.addr(i, ops[0]), self.xmm(i, ops[1])))
        elif mn in ("unpcklps", "unpckhps"):
            e("sse_%s(&%s, %s);" % (mn, self.xmm(i, ops[0]), src128(ops[1])))
        elif mn == "movmskps":
            e(self.set(i, ops[0], "sse_movmskps(%s)" % self.xmm(i, ops[1])))
        elif mn in ("minps", "maxps", "minss", "maxss"):
            # x86 semantics: the second operand is returned when either is NaN or both are zero
            x = self.xmm(i, ops[0])
            if mn in ("minps", "maxps"):
                e("sse_%s(&%s, %s);" % (mn, x, src128(ops[1])))
            else:
                src = ("%s.f[0]" % self.xmm(i, ops[1])) if isx(ops[1]) else "MF32(%s)" % self.addr(i, ops[1])
                cmpop = "<" if mn.startswith("min") else ">"
                e("{ float b_ = %s; %s.f[0] = %s.f[0] %s b_ ? %s.f[0] : b_; }" % (src, x, x, cmpop, x))
        elif mn == "cvtsi2ss":
            e("%s.f[0] = (float)(int32_t)%s;" % (self.xmm(i, ops[0]), self.get(i, ops[1])))
        elif mn in ("cvttss2si", "cvtss2si"):
            src = ("%s.f[0]" % self.xmm(i, ops[1])) if isx(ops[1]) else "MF32(%s)" % self.addr(i, ops[1])
            fn = "truncf" if mn == "cvttss2si" else "nearbyintf"
            e(self.set(i, ops[0], "(uint32_t)cvt_f2i(%s(%s))" % (fn, src)))
        elif mn in ("cvtps2dq", "cvttps2dq", "cvtdq2ps", "packuswb", "packsswb", "packssdw"):
            e("sse_%s(&%s, %s);" % (mn, self.xmm(i, ops[0]), src128(ops[1])))
        elif mn == "shufpd":
            x = self.xmm(i, ops[0])
            imm = ops[2].imm & 3
            e("{ Xmm d_ = %s, s_ = %s; %s.q[0] = d_.q[%d]; %s.q[1] = s_.q[%d]; }" % (
                x, src128(ops[1]), x, imm & 1, x, imm >> 1))
        elif mn in ("rsqrtss", "rcpss", "rsqrtps", "rcpps", "sqrtps"):
            x = self.xmm(i, ops[0])
            if mn.endswith("ss"):
                fn = {"rsqrt": "1.0f / sqrtf(%s)", "rcp": "1.0f / (%s)"}[mn[:-2]]
                src = ("%s.f[0]" % self.xmm(i, ops[1])) if isx(ops[1]) else "MF32(%s)" % self.addr(i, ops[1])
                e("%s.f[0] = %s;" % (x, fn % src))
            else:
                e("sse_%s(&%s, %s);" % (mn, x, src128(ops[1])))
        elif mn in ("comiss", "ucomiss"):
            src = ("%s.f[0]" % self.xmm(i, ops[1])) if isx(ops[1]) else "MF32(%s)" % self.addr(i, ops[1])
            e("{ float a_ = %s.f[0], b_ = %s; if (a_ != a_ || b_ != b_) { f.zf = f.pf = f.cf = 1; } "
              "else { f.zf = a_ == b_; f.pf = 0; f.cf = a_ < b_; } f.of = f.sf = 0; }" % (self.xmm(i, ops[0]), src))
        elif mn.startswith("cmp") and mn[-2:] in ("ps", "pd", "ss", "sd") and mn[3:-2] in CMP_PRED:
            x = self.xmm(i, ops[0])
            kind = mn[-2:]
            fld, n = ("d", 2) if kind[1] == "d" else ("f", 4)
            if kind[0] == "s":
                n = 1
            if kind[0] == "s" and not isx(ops[1]):
                src = "({ Xmm t_ = {0}; t_.%s[0] = MF%d(%s); t_; })" % (fld, 64 if fld == "d" else 32,
                                                                       self.addr(i, ops[1]))
            else:
                src = src128(ops[1])
            ufld = "q" if fld == "d" else "u"
            ones = "~0ull" if fld == "d" else "~0u"
            pred = CMP_PRED[mn[3:-2]]
            e("{ Xmm s_ = %s; for (int k_ = 0; k_ < %d; k_++) { %s a_ = %s.%s[k_], b_ = s_.%s[k_]; "
              "%s.%s[k_] = (%s) ? %s : 0; } }" % (src, n, "double" if fld == "d" else "float", x, fld, fld,
                                                 x, ufld, pred, ones))
        elif mn in ("psllq", "psrlq", "pslld", "psrld", "psrad", "psllw", "psrlw", "psraw"):
            x = self.xmm(i, ops[0])
            cnt = "%d" % ops[1].imm if ops[1].type == x86.X86_OP_IMM else "(%s.q[0] > 64 ? 64 : (int)%s.q[0])" % (
                src128(ops[1]), src128(ops[1]))
            lane, n, bits = {"q": ("q", 2, 64), "d": ("u", 4, 32), "w": ("w", 8, 16)}[mn[-1]]
            if mn[3] == "a":
                st = "int32_t" if lane == "u" else "int16_t"
                e("{ int n_ = %s; if (n_ > %d) n_ = %d; for (int k_ = 0; k_ < %d; k_++) %s.%s[k_] = "
                  "(%s)((%s)%s.%s[k_] >> n_); }" % (cnt, bits - 1, bits - 1, n, x, lane,
                                                    "uint32_t" if lane == "u" else "uint16_t", st, x, lane))
            else:
                sh = "<<" if mn[2] == "l" else ">>"
                e("{ int n_ = %s; for (int k_ = 0; k_ < %d; k_++) %s.%s[k_] = n_ >= %d ? 0 : %s.%s[k_] %s n_; }" % (
                    cnt, n, x, lane, bits, x, lane, sh))
        elif mn in ("paddd", "paddw", "psubw", "pmaxsw", "pminsw", "pcmpeqw", "pmullw"):
            e("sse_%s(&%s, %s);" % (mn, self.xmm(i, ops[0]), src128(ops[1])))
        elif mn in ("punpcklwd", "punpckhwd", "punpckldq", "punpckhdq", "punpcklbw", "punpckhbw", "punpcklqdq",
                    "punpckhqdq"):
            x = self.xmm(i, ops[0])
            lane, n = {"bw": ("b", 16), "wd": ("w", 8), "dq": ("u", 4), "qdq": ("q", 2)}[
                "qdq" if mn.endswith("qdq") else mn[-2:]]
            h = n // 2 if mn[6] == "h" else 0
            e("{ Xmm d_ = %s, s_ = %s; for (int k_ = 0; k_ < %d; k_++) { %s.%s[2 * k_] = d_.%s[%d + k_]; "
              "%s.%s[2 * k_ + 1] = s_.%s[%d + k_]; } }" % (x, src128(ops[1]), n // 2, x, lane, lane, h, x, lane,
                                                          lane, h))
        elif mn == "packssdw":
            x = self.xmm(i, ops[0])
            e("{ Xmm d_ = %s, s_ = %s; for (int k_ = 0; k_ < 4; k_++) { int32_t a_ = d_.i[k_], b_ = s_.i[k_]; "
              "%s.w[k_] = (uint16_t)(a_ > 32767 ? 32767 : a_ < -32768 ? -32768 : a_); "
              "%s.w[k_ + 4] = (uint16_t)(b_ > 32767 ? 32767 : b_ < -32768 ? -32768 : b_); } }" % (
                  x, src128(ops[1]), x, x))
        elif mn == "cvtdq2ps":
            x = self.xmm(i, ops[0])
            e("{ Xmm s_ = %s; for (int k_ = 0; k_ < 4; k_++) %s.f[k_] = (float)s_.i[k_]; }" % (src128(ops[1]), x))
        else:
            e("%s rt_unimpl(c, 0x%Xu, \"%s\");" % (SPILL_H, i.address, mn))
        return o

    # ---------------- function ----------------
    def emit(self):
        hdr = "LIFT_FN void f_%X%s LIFT_SIG {" % (self.f, "_guest" if self.f in HOST_OVERRIDES.get(MOD, ()) else "")
        body = []
        order = sorted(self.blocks)
        if order[0][0] != self.f:
            body.append("    goto L_%X;" % self.f)
        head = img[self.f - BASE:self.f - BASE + 5]
        frame = head[:3] == b"\x55\x8b\xec" or head == b"\x8b\xff\x55\x8b\xec"  # optional hot-patch mov edi, edi
        self.frame = frame

        # Decode all blocks once and detect backward-branch spin-wait loop headers.
        # Only spin-wait loops (small loops with non-stack loads, 0 non-stack stores,
        # 0 calls/atomics/pauses) need LOOP_BARRIER(); computational/array/skinning loops
        # run barrier-free so Clang unlocks full LICM, CSE, and NEON auto-vectorization.
        decoded = []
        back_edges = []
        for bi, (a, b) in enumerate(order):
            insns = decode_block(a, b)
            if not insns or insns[-1].address + insns[-1].size != b:
                raise Unsupported("decode %X" % a)
            decoded.append((a, b, insns))

        nblk = len(decoded)
        blk_idx = {a: bi for bi, (a, _, _) in enumerate(decoded)}
        blk_has_call = [False] * nblk
        blk_has_sh_store = [False] * nblk
        blk_sh_loads = [[] for _ in range(nblk)]
        blk_induct = [set() for _ in range(nblk)]
        blk_stack_const = [set() for _ in range(nblk)]
        blk_reg_copies = [[] for _ in range(nblk)]   # (dst32, src32)
        blk_load_deps = [[] for _ in range(nblk)]    # (dst32, base32, idx32)

        def reg32_of(rname):
            if rname in REG32:
                return rname
            if rname in REG16:
                return REG16[rname]
            if rname in REG8L:
                return REG8L[rname]
            if rname in REG8H:
                return REG8H[rname]
            return None

        for bi, (a, b, insns) in enumerate(decoded):
            for i in insns:
                mn = i.mnemonic
                ops = i.operands
                if mn == "call" or mn.startswith("lock ") or mn == "pause":
                    blk_has_call[bi] = True
                elif mn == "xchg" and any(op.type == x86.X86_OP_MEM for op in ops):
                    blk_has_call[bi] = True
                if mn != "lea":
                    for op in ops:
                        if op.type == x86.X86_OP_MEM and not stack_op(i, op, frame):
                            if op.access & 1:
                                b32 = reg32_of(i.reg_name(op.mem.base)) if op.mem.base else None
                                x32 = reg32_of(i.reg_name(op.mem.index)) if op.mem.index else None
                                blk_sh_loads[bi].append((b32, x32))
                            if op.access & 2:
                                blk_has_sh_store[bi] = True
                # Classify register updates for pointer-invariant spin-wait detection
                tail_mn = mn.split()[-1]
                if tail_mn in ("movsb", "movsw", "movsd", "cmpsb", "cmpsw", "cmpsd"):
                    blk_induct[bi].update(("esi", "edi", "ecx"))
                elif tail_mn in ("stosb", "stosw", "stosd", "scasb", "scasw", "scasd"):
                    blk_induct[bi].update(("edi", "ecx"))
                elif tail_mn in ("lodsb", "lodsw", "lodsd"):
                    blk_induct[bi].update(("esi", "ecx"))
                elif mn == "loop":
                    blk_induct[bi].add("ecx")
                elif ops and ops[0].type == x86.X86_OP_REG:
                    d32 = reg32_of(i.reg_name(ops[0].reg))
                    if d32:
                        if mn in ("inc", "dec", "add", "sub", "adc", "sbb", "shl", "sal", "shr", "sar", "rol", "ror"):
                            blk_induct[bi].add(d32)
                        elif mn == "lea" and len(ops) >= 2 and ops[1].type == x86.X86_OP_MEM:
                            b32 = reg32_of(i.reg_name(ops[1].mem.base)) if ops[1].mem.base else None
                            x32 = reg32_of(i.reg_name(ops[1].mem.index)) if ops[1].mem.index else None
                            if d32 == b32 or d32 == x32:
                                blk_induct[bi].add(d32)
                            else:
                                if b32:
                                    blk_reg_copies[bi].append((d32, b32))
                                if x32:
                                    blk_reg_copies[bi].append((d32, x32))
                        elif mn in ("mov", "movzx", "movsx") and len(ops) >= 2:
                            if ops[1].type == x86.X86_OP_IMM:
                                blk_stack_const[bi].add(d32)
                            elif ops[1].type == x86.X86_OP_MEM:
                                if stack_op(i, ops[1], frame):
                                    blk_stack_const[bi].add(d32)
                                else:
                                    b32 = reg32_of(i.reg_name(ops[1].mem.base)) if ops[1].mem.base else None
                                    x32 = reg32_of(i.reg_name(ops[1].mem.index)) if ops[1].mem.index else None
                                    if d32 == b32 or d32 == x32:
                                        blk_induct[bi].add(d32)
                                    else:
                                        blk_load_deps[bi].append((d32, b32, x32))
                            elif ops[1].type == x86.X86_OP_REG:
                                s32 = reg32_of(i.reg_name(ops[1].reg))
                                if s32:
                                    blk_reg_copies[bi].append((d32, s32))
                if mn in ("loop", "jecxz") or x86.X86_GRP_JUMP in i.groups:
                    op0 = ops[0] if ops else None
                    if op0 and op0.type == x86.X86_OP_IMM:
                        t = op0.imm & 0xFFFFFFFF
                        if t in blk_idx and t <= i.address:
                            back_edges.append((blk_idx[t], bi))
                    elif mn == "jmp":
                        if i.address in jump_tables:
                            for t in jump_tables[i.address]:
                                if t in blk_idx and t <= i.address:
                                    back_edges.append((blk_idx[t], bi))
                        elif not (op0 and op0.type == x86.X86_OP_MEM and not op0.mem.base and
                                  not op0.mem.index and (op0.mem.disp & 0xFFFFFFFF) in iat):
                            for bs in self.block_starts:
                                if bs <= i.address:
                                    back_edges.append((blk_idx[bs], bi))

        loop_headers = set()
        for h_bi, s_bi in back_edges:
            if s_bi - h_bi <= 8:
                any_call = any(blk_has_call[k] for k in range(h_bi, s_bi + 1))
                any_st = any(blk_has_sh_store[k] for k in range(h_bi, s_bi + 1))
                if not any_call and not any_st:
                    sh_loads = [ld for k in range(h_bi, s_bi + 1) for ld in blk_sh_loads[k]]
                    if sh_loads:
                        sc = set().union(*(blk_stack_const[k] for k in range(h_bi, s_bi + 1)))
                        var = set().union(*(blk_induct[k] for k in range(h_bi, s_bi + 1))) - sc
                        copies = [e for k in range(h_bi, s_bi + 1) for e in blk_reg_copies[k]]
                        ldeps = [e for k in range(h_bi, s_bi + 1) for e in blk_load_deps[k]]
                        ch = True
                        while ch:
                            ch = False
                            for dst, src in copies:
                                if src in var and dst not in var and dst not in sc:
                                    var.add(dst)
                                    ch = True
                            for dst, b32, x32 in ldeps:
                                if ((b32 and b32 in var) or (x32 and x32 in var)) and dst not in var and dst not in sc:
                                    var.add(dst)
                                    ch = True
                        # Only emit LOOP_BARRIER() if at least one shared load has loop-invariant address
                        if any((b32 is None or b32 not in var) and (x32 is None or x32 not in var)
                               for b32, x32 in sh_loads):
                            loop_headers.add(decoded[h_bi][0])

        # Backward CFG flag liveness analysis: eliminates ~65-75% of flag computations & 99.9% of parity.
        succs = [[] for _ in range(nblk)]
        b_gen = [0] * nblk
        b_kill = [0] * nblk
        i_gk = []
        for bi, (a, b, insns) in enumerate(decoded):
            gk = [insn_flag_use_kill(i) for i in insns]
            i_gk.append(gk)
            g, kl = 0, 0
            for ig, ik in reversed(gk):
                g = (g & ~ik) | ig
                kl = (kl | ik) & ~ig
            b_gen[bi], b_kill[bi] = g, kl
            last = insns[-1]
            nxt = last.address + last.size
            lmn = last.mnemonic
            lg = set(last.groups)
            if x86.X86_GRP_RET in lg:
                pass
            elif lmn == "jmp":
                op0 = last.operands[0] if last.operands else None
                if op0 and op0.type == x86.X86_OP_IMM:
                    t = op0.imm & 0xFFFFFFFF
                    if t in blk_idx:
                        succs[bi].append(blk_idx[t])
                elif last.address in jump_tables:
                    for t in jump_tables[last.address]:
                        if t in blk_idx:
                            succs[bi].append(blk_idx[t])
                elif not (op0 and op0.type == x86.X86_OP_MEM and not op0.mem.base and
                          not op0.mem.index and (op0.mem.disp & 0xFFFFFFFF) in iat):
                    # Indirect intra-function dispatch: conservatively live across all blocks
                    succs[bi] = list(range(nblk))
            elif lmn in ("loop", "jecxz") or x86.X86_GRP_JUMP in lg:
                op0 = last.operands[0] if last.operands else None
                if op0 and op0.type == x86.X86_OP_IMM:
                    t = op0.imm & 0xFFFFFFFF
                    if t in blk_idx:
                        succs[bi].append(blk_idx[t])
                if nxt in blk_idx:
                    succs[bi].append(blk_idx[nxt])
            else:
                if nxt in blk_idx:
                    succs[bi].append(blk_idx[nxt])

        live_in = [0] * nblk
        live_out = [0] * nblk
        changed = True
        while changed:
            changed = False
            for bi in range(nblk - 1, -1, -1):
                lo = 0
                for si in succs[bi]:
                    lo |= live_in[si]
                li = (lo & ~b_kill[bi]) | b_gen[bi]
                if lo != live_out[bi] or li != live_in[bi]:
                    live_out[bi] = lo
                    live_in[bi] = li
                    changed = True

        for bi, (a, b, insns) in enumerate(decoded):
            body.append("L_%X:" % a)
            if a in loop_headers:
                body.append("    LOOP_BARRIER();")
            # Compute per-instruction live_after mask backwards within this block
            la_arr = [0] * len(insns)
            cur_l = live_out[bi]
            for k in range(len(insns) - 1, -1, -1):
                la_arr[k] = cur_l
                ig, ik = i_gk[bi][k]
                cur_l = (cur_l & ~ik) | ig
            ld_pending = False
            x87_wins = self.find_x87_windows(insns)
            win_end = -1
            win_flush_ret = False
            self._xst_d = None
            for k, i in enumerate(insns):
                if k in x87_wins:
                    win_end, win_flush_ret = x87_wins[k]
                    self._xst_d = 0
                last = k == len(insns) - 1
                nxt = i.address + i.size
                self._lf = la_arr[k]
                lines = self.lift_terminator(i, nxt) if self.is_term(i) else None
                if lines is not None:
                    # x86 never lets a later load pass an earlier one; ARM
                    # does, so a flag test followed by reads of the data it
                    # guards needs a load fence where control leaves the block.
                    if ld_pending and i.mnemonic != "call" and i.mnemonic != "jmp":
                        lines = ["LD_FENCE();"] + lines
                        ld_pending = False
                else:
                    lines = self.lift(i)
                    if shared_load(i, frame):
                        ld_pending = True
                    lines = mem_order(i, lines, frame)
                for line in lines:
                    body.append("    " + line)
                if k == win_end:
                    if win_flush_ret:
                        assert self._xst_d == 1, "x87 SSA flush_ret depth %d at %X" % (self._xst_d, i.address)
                        body.append("    fpush(c, xst_0);")
                    else:
                        assert self._xst_d == 0, "x87 SSA balanced depth %d at %X" % (self._xst_d, i.address)
                    self._xst_d = None
                    win_end = -1
                    win_flush_ret = False
                if last and not self.is_term(i):
                    # fall through into the next block
                    if bi + 1 < len(order) and order[bi + 1][0] == nxt:
                        pass
                    else:
                        body.append("    " + self.goto(nxt))
            assert self._xst_d is None, "unclosed x87 SSA window in %X" % self.f
        if self.need_dispatch:
            cases = " ".join("case 0x%Xu: goto L_%X;" % (b, b) for b in sorted(self.block_starts))
            body.append("L_dispatch:")
            body.append("    switch (jt_) { %s default: %s RT_CALL_BRIDGE(jt_); return; }" % (cases, SPILL_D))

        uses_edi = any("edi" in ln for ln in body)
        sfx = "_EDI" if uses_edi else "_NOEDI"
        used_xmm = sorted(self.used_xmm)
        xmm_sp = " ".join("c->xmm[%d] = xmm%d;" % (k, k) for k in used_xmm)
        xmm_rl = " ".join("xmm%d = c->xmm[%d];" % (k, k) for k in used_xmm)
        o = self.out
        o.append(hdr)
        o.append("    LIFT_PROLOGUE%s();" % sfx)
        if used_xmm:
            o.append("    Xmm " + ", ".join("xmm%d = c->xmm[%d]" % (k, k) for k in used_xmm) + ";")
        if self.max_xst:
            o.append("    double " + ", ".join("xst_%d = 0.0" % k for k in range(self.max_xst)) + ";")
        for ln in body:
            if "SPILL_" in ln or "RELOAD_" in ln or "CALL_IC2(" in ln or "XMM_" in ln:
                if used_xmm:
                    ln = (ln.replace("XMM_SP();", xmm_sp)
                            .replace("XMM_RL();", xmm_rl)
                            .replace("SPILL_D();", "%s SPILL_D%s();" % (xmm_sp, sfx))
                            .replace("RELOAD_D();", "RELOAD_D%s(); %s" % (sfx, xmm_rl))
                            .replace("SPILL_H();", "%s SPILL_H%s();" % (xmm_sp, sfx))
                            .replace("RELOAD_H();", "RELOAD_H%s(); %s" % (sfx, xmm_rl))
                            .replace("CALL_IC2(", "CALL_IC2%s(" % sfx))
                else:
                    ln = (ln.replace("XMM_SP(); ", "").replace(" XMM_RL();", "")
                            .replace("XMM_SP();", "").replace("XMM_RL();", "")
                            .replace("SPILL_D()", "SPILL_D%s()" % sfx)
                            .replace("RELOAD_D()", "RELOAD_D%s()" % sfx)
                            .replace("SPILL_H()", "SPILL_H%s()" % sfx)
                            .replace("RELOAD_H()", "RELOAD_H%s()" % sfx)
                            .replace("CALL_IC2(", "CALL_IC2%s(" % sfx))
            o.append(ln)
        o.append("}")
        return o

    def is_term(self, i):
        g = set(i.groups)
        return i.mnemonic in ("call", "loop", "jecxz") or x86.X86_GRP_JUMP in g or x86.X86_GRP_RET in g

    @staticmethod
    def inline_import(imp):
        impl = imp.lower()
        if impl.endswith("!interlockedincrement"):
            return ("{ uint32_t p_ = M32(esp); esp += 4; "
                    "eax = __atomic_add_fetch((uint32_t *)(mem_ + p_), 1u, __ATOMIC_SEQ_CST); }")
        if impl.endswith("!interlockeddecrement"):
            return ("{ uint32_t p_ = M32(esp); esp += 4; "
                    "eax = __atomic_sub_fetch((uint32_t *)(mem_ + p_), 1u, __ATOMIC_SEQ_CST); }")
        if impl.endswith("!interlockedexchange"):
            return ("{ uint32_t p_ = M32(esp), v_ = M32(esp + 4); esp += 8; "
                    "eax = __atomic_exchange_n((uint32_t *)(mem_ + p_), v_, __ATOMIC_SEQ_CST); }")
        if impl.endswith("!interlockedexchangeadd"):
            return ("{ uint32_t p_ = M32(esp), v_ = M32(esp + 4); esp += 8; "
                    "eax = __atomic_fetch_add((uint32_t *)(mem_ + p_), v_, __ATOMIC_SEQ_CST); }")
        if impl.endswith("!interlockedcompareexchange"):
            return ("{ uint32_t p_ = M32(esp), x_ = M32(esp + 4), exp_ = M32(esp + 8); esp += 12; "
                    "__atomic_compare_exchange_n((uint32_t *)(mem_ + p_), &exp_, x_, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); "
                    "eax = exp_; }")
        if impl.endswith("!getcurrentthreadid"):
            return "eax = M32(c->fs_base + 0x24u);"
        if impl.endswith("!getlasterror"):
            return "eax = M32(c->fs_base + 0x34u);"
        if impl.endswith("!setlasterror"):
            return "{ uint32_t e_ = M32(esp); esp += 4; M32(c->fs_base + 0x34u) = e_; }"
        if impl.endswith("!gettickcount"):
            return "eax = rt_tick_ms();"
        if impl.endswith("!queryperformancecounter"):
            return ("{ uint32_t p_ = M32(esp); esp += 4; uint64_t q_ = rt_cntvct_inline(); "
                    "M32(p_) = (uint32_t)q_; M32(p_ + 4u) = (uint32_t)(q_ >> 32); eax = 1u; }")
        if impl.endswith("!tlsgetvalue"):
            return ("{ uint32_t ti_ = M32(esp); esp += 4; M32(c->fs_base + 0x34u) = 0; "
                    "eax = ti_ < 64u ? M32(c->fs_base + 0xE10u + 4u * ti_) : "
                    "(ti_ < 576u ? M32(c->fs_base + 0x1800u + 4u * (ti_ - 64u)) : 0u); }")
        if impl.endswith("!entercriticalsection"):
            return ("{ uint32_t cs_ = M32(esp); esp += 4; uint32_t tid_ = M32(c->fs_base + 0x24u); "
                    "if (__builtin_expect(__atomic_load_n((uint32_t *)(mem_ + cs_ + 0xCu), __ATOMIC_RELAXED) == tid_, 0)) { "
                    "M32(cs_ + 8u)++; } else { uint32_t exp_ = 0u; "
                    "if (__builtin_expect(__atomic_compare_exchange_n((uint32_t *)(mem_ + cs_), &exp_, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED), 1)) { "
                    "M32(cs_ + 8u) = 1u; __atomic_store_n((uint32_t *)(mem_ + cs_ + 0xCu), tid_, __ATOMIC_RELAXED); } "
                    "else { rt_cs_enter_slow(c, cs_); } } }")
        if impl.endswith("!leavecriticalsection"):
            return ("{ uint32_t cs_ = M32(esp); esp += 4; uint32_t r_ = M32(cs_ + 8u) - 1u; M32(cs_ + 8u) = r_; "
                    "if (__builtin_expect(r_ == 0u, 1)) { "
                    "__atomic_store_n((uint32_t *)(mem_ + cs_ + 0xCu), 0u, __ATOMIC_RELAXED); "
                    "if (__builtin_expect(__atomic_exchange_n((uint32_t *)(mem_ + cs_), 0u, __ATOMIC_RELEASE) != 1u, 0)) "
                    "rt_cs_leave_slow(cs_); } }")
        if impl.endswith("!tryentercriticalsection"):
            return ("{ uint32_t cs_ = M32(esp); esp += 4; uint32_t tid_ = M32(c->fs_base + 0x24u); "
                    "if (__atomic_load_n((uint32_t *)(mem_ + cs_ + 0xCu), __ATOMIC_RELAXED) == tid_) { "
                    "M32(cs_ + 8u)++; eax = 1u; } else { uint32_t exp_ = 0u; "
                    "if (__atomic_compare_exchange_n((uint32_t *)(mem_ + cs_), &exp_, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) { "
                    "M32(cs_ + 8u) = 1u; __atomic_store_n((uint32_t *)(mem_ + cs_ + 0xCu), tid_, __ATOMIC_RELAXED); eax = 1u; } "
                    "else { eax = 0u; } } }")
        return None

    def lift_terminator(self, i, nxt):
        mn = i.mnemonic
        op = i.operands[0] if i.operands else None
        if mn == "call":
            direct = op.type == x86.X86_OP_IMM
            tgt = (op.imm if direct else op.mem.disp) & 0xFFFFFFFF
            if direct or (op.type == x86.X86_OP_MEM and not op.mem.base and not op.mem.index):
                imp = import_via(tgt)
                if imp:
                    if imp.endswith("!_setjmp3"):
                        # setjmp must run in this C frame so a later longjmp can return here
                        return ["{ esp -= 4; M32(esp) = 0x%Xu; %s if (setjmp(*rt_setjmp_slot(c, M32(esp + 4)))) { %s } "
                                "else { rt_setjmp3(c); %s } }" % (nxt, SPILL_H, RELOAD_H, RELOAD_H)]
                    inl = self.inline_import(imp)
                    if inl:
                        return [inl]
            if direct:
                return [self.call_direct(op.imm & 0xFFFFFFFF, nxt)]
            t = self.get(i, op, 4)
            # 2-entry polymorphic per-site inline cache (zero register spills on lifted C++ vtable calls)
            return ["{ uint32_t t_ = %s; XMM_SP(); CALL_IC2(t_, 0x%Xu); XMM_RL(); }" % (t, nxt)]
        if x86.X86_GRP_RET in i.groups:
            n = op.imm if op else 0
            return ["esp += %d; %s return;" % (4 + n, SPILL_D)]
        if mn == "jmp":
            if op.type == x86.X86_OP_IMM:
                tgt = op.imm & 0xFFFFFFFF
                imp = import_via(tgt)
                if imp:
                    inl = self.inline_import(imp)
                    if inl:
                        return ["{ esp += 4; %s %s return; }" % (inl, SPILL_D)]
                return [self.goto(tgt)]
            if i.address in jump_tables:
                tgts = sorted({t for t in jump_tables[i.address] if t in self.block_starts})
                if tgts:
                    cases = " ".join("case 0x%Xu: goto L_%X;" % (t, t) for t in tgts)
                    return ["{ uint32_t jt_ = %s; switch (jt_) { %s default: %s RT_CALL_BRIDGE(jt_); return; } }" % (
                        self.get(i, op, 4), cases, SPILL_D)]
                return [self.indirect_jump(i, self.get(i, op, 4))]
            if op.type == x86.X86_OP_MEM and not op.mem.base and not op.mem.index and \
                    (op.mem.disp & 0xFFFFFFFF) in iat:
                disp = op.mem.disp & 0xFFFFFFFF
                inl = self.inline_import(iat[disp])
                if inl:
                    return ["{ esp += 4; %s %s return; }" % (inl, SPILL_D)]
                return ["{ %s RT_CALL_BRIDGE(M32(0x%Xu)); return; }" % (SPILL_D, disp)]
            return [self.indirect_jump(i, self.get(i, op, 4))]
        if mn == "loop":
            return ["if (--ecx) %s" % self.goto(op.imm), self.goto(nxt)]
        if mn == "jecxz":
            return ["if (!ecx) %s" % self.goto(op.imm), self.goto(nxt)]
        if mn.startswith("j"):
            cond = self.COND[mn[1:]]
            return ["if (%s) %s" % (cond, self.goto(op.imm & 0xFFFFFFFF)), self.goto(nxt)]
        raise Unsupported(mn)


def write_if_changed(path, text):
    try:
        if open(path).read() == text:
            return
    except OSError:
        pass
    open(path, "w").write(text)


def main():
    os.makedirs(OUT, exist_ok=True)
    funcs = {int(k, 16): [tuple(b) for b in v] for k, v in data["functions"].items()}
    # Pass 1: lift; drop functions that contain junk (data decoded as code).
    good = {}
    failed = {}
    all_funcs = set(funcs)
    for rnd in range(3):
        good.clear()
        xmm_funcs = 0
        x87_funcs = 0
        x87_ops = 0
        for fa, blocks in sorted(funcs.items()):
            if fa in failed:
                continue
            try:
                L = Lifter(fa, blocks, all_funcs)
                good[fa] = (L.emit(), L.calls)
                if L.used_xmm:
                    xmm_funcs += 1
                if L.max_xst:
                    x87_funcs += 1
                    x87_ops += L.x87_ssa_ops
            except Unsupported as ex:
                failed[fa] = str(ex)
        new_all = set(good)
        if new_all == all_funcs:
            break
        all_funcs = new_all
    reasons = {}
    for v in failed.values():
        k = v.split()[0] + " " + v.split()[1] if len(v.split()) > 1 else v
        reasons[k] = reasons.get(k, 0) + 1
    print("lifted", len(good), "rejected", len(failed),
          "xmm_ssa_funcs", xmm_funcs, "x87_ssa_funcs", x87_funcs, "x87_ssa_ops", x87_ops)
    print(sorted(reasons.items(), key=lambda x: -x[1])[:30])

    names = sorted(good)
    funcs_hdr = (
        '#pragma once\n#include "x86.h"\n'
        '#if defined(__aarch64__) && defined(LB_REG_ABI)\n'
        '#define LIFT_FN  __attribute__((preserve_none))\n'
        '#define LIFT_SIG (void)\n'
        '#define LIFT_ARG\n'
        '#else\n'
        '#define LIFT_FN\n'
        '#define LIFT_SIG (CPU * restrict c)\n'
        '#define LIFT_ARG c\n'
        '#endif\n'
    )
    write_if_changed(os.path.join(OUT, "funcs_%s.h" % MOD),
                     funcs_hdr + "".join("LIFT_FN void f_%X LIFT_SIG;\n" % fa for fa in names))
    # Bucket by address so that local changes only touch a few files.
    lo, hi = names[0], names[-1] + 1
    buckets = [[] for _ in range(FILES)]
    for fa in names:
        buckets[(fa - lo) * FILES // (hi - lo)].append(fa)
    for k in range(FILES):
        chunk = buckets[k]
        text = '#include "funcs_%s.h"\n#include "lift_prelude.h"\n\n' % MOD
        text += "".join("\n".join(good[fa][0]) + "\n\n" for fa in chunk)
        write_if_changed(os.path.join(OUT, "%s_%02d.c" % (MOD, k)), text)
    text = '#include "funcs_%s.h"\n#include "rt_table.h"\nconst FnEntry g_fn_table_%s[] = {\n' % (MOD, MOD)
    text += "".join("    {0x%Xu, (GuestFn)(void *)f_%X},\n" % (fa, fa) for fa in names)
    text += "};\nconst unsigned g_fn_count_%s = %d;\n" % (MOD, len(names))
    write_if_changed(os.path.join(OUT, "%s_table.c" % MOD), text)
    json.dump({hex(k): v for k, v in failed.items()}, open(os.path.join(OUT, "%s_rejected.json" % MOD), "w"), indent=0)


if __name__ == "__main__":
    main()
