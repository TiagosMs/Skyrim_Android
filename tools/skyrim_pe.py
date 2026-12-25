#!/usr/bin/env python3
"""PE inspection and runtime address discovery for Skyrim (2011, 32-bit x86).

Supports Steam (unpacked via Steamless) and personal/DRM-free/retail copies of
TESV.exe without requiring a hardcoded Steam SHA-1 or fixed filename.
"""
import argparse
import hashlib
import os
import struct
import sys

EXE_CANDIDATES = ("TESV_unpacked.exe", "TESV.exe.unpacked.exe", "TESV.exe")
DLL_NAMES = ("d3dx9_42.dll", "binkw32.dll", "X3DAudio1_7.dll")
REDIST_SUBDIRS = ("", "redist", "Redist", "REDIST")

# Default addresses for TESV.exe 1.9.32.0.8 (used only as fallback info).
DEFAULT_META = {
    "timestamp": 0x51437CE5,
    "entry": 0x00F568A1,
    "image_size": 0x01988000,
    "text_rva": 0x00001000,
    "text_vsz": 0x00C6931A,
    "gamepad_enable": 0x012C3650,
    "imenu_render": 0x00847000,
    "vt_hud": 0x010E537C,
    "vt_favorites": 0x010E4E18,
}


def find_ci(directory, name):
    if not directory or not os.path.isdir(directory):
        return None
    direct = os.path.join(directory, name)
    if os.path.exists(direct):
        return direct
    target = name.lower()
    for entry in os.listdir(directory):
        if entry.lower() == target:
            return os.path.join(directory, entry)
    return None


def find_dll(game_dir, dll_name, extra_dir=None):
    dirs = [game_dir] + ([extra_dir] if extra_dir else [])
    for root in dirs:
        for sub in REDIST_SUBDIRS:
            d = os.path.join(root, sub) if sub else root
            hit = find_ci(d, dll_name)
            if hit and os.path.isfile(hit):
                return hit
    return None


def parse_pe(path):
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 0x40 or data[:2] != b"MZ":
        return {"ok": False, "error": "not a valid MZ/PE executable", "path": path}
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off:pe_off + 4] != b"PE\x00\x00":
        return {"ok": False, "error": "missing PE signature", "path": path}
    machine, nsec, timestamp, _, _, optsz, _ = struct.unpack_from("<HHIIIHH", data, pe_off + 4)
    opt_off = pe_off + 24
    if opt_off + optsz > len(data) or optsz < 24:
        return {"ok": False, "error": "truncated PE optional header", "path": path}
    magic = struct.unpack_from("<H", data, opt_off)[0]
    is_64 = (machine == 0x8664) or (magic == 0x020B)
    is_32 = (machine == 0x014C) and (magic == 0x010B)
    ep_rva = struct.unpack_from("<I", data, opt_off + 16)[0]
    if is_32 and optsz >= 64:
        image_base = struct.unpack_from("<I", data, opt_off + 28)[0]
        image_size = struct.unpack_from("<I", data, opt_off + 56)[0]
    elif is_64 and optsz >= 64:
        image_base = struct.unpack_from("<Q", data, opt_off + 24)[0]
        image_size = struct.unpack_from("<I", data, opt_off + 56)[0]
    else:
        image_base, image_size = 0, 0

    sec_off = opt_off + optsz
    sections = []
    has_bind = False
    text_rva = 0
    text_vsz = 0
    for i in range(nsec):
        off = sec_off + 40 * i
        if off + 40 > len(data):
            break
        raw_name = data[off:off + 8].rstrip(b"\x00").decode("latin1", "replace")
        vsz, va, rawsz, raw_ptr = struct.unpack_from("<IIII", data, off + 8)
        chars = struct.unpack_from("<I", data, off + 36)[0]
        sections.append({
            "name": raw_name,
            "va": image_base + va,
            "rva": va,
            "vsz": vsz,
            "raw": raw_ptr,
            "rawsz": rawsz,
            "chars": chars,
        })
        if raw_name == ".bind":
            has_bind = True
        if raw_name == ".text" and text_rva == 0:
            text_rva, text_vsz = va, vsz

    info = {
        "ok": True,
        "path": path,
        "size": len(data),
        "sha1": hashlib.sha1(data).hexdigest(),
        "machine": machine,
        "magic": magic,
        "is_32": is_32,
        "is_64": is_64,
        "timestamp": timestamp,
        "image_base": image_base,
        "entry": image_base + ep_rva if ep_rva else 0,
        "image_size": image_size,
        "text_rva": text_rva,
        "text_vsz": text_vsz,
        "has_bind": has_bind,
        "sections": sections,
        "_data": data,
    }
    return info


def _find_sec(info, name):
    for s in info["sections"]:
        if s["name"] == name:
            return s
    return None


def _va_to_off(info, va):
    for s in info["sections"]:
        if s["va"] <= va < s["va"] + s["rawsz"]:
            return s["raw"] + (va - s["va"])
    return None


def _u32(info, va):
    off = _va_to_off(info, va)
    if off is None or off + 4 > len(info["_data"]):
        return None
    return struct.unpack_from("<I", info["_data"], off)[0]


def _find_ascii_va(info, needle):
    data = info["_data"]
    hits = []
    for s in info["sections"]:
        if s["rawsz"] == 0:
            continue
        blob = data[s["raw"]:s["raw"] + s["rawsz"]]
        pos = 0
        while True:
            idx = blob.find(needle, pos)
            if idx < 0:
                break
            hits.append(s["va"] + idx)
            pos = idx + 1
    return hits


def _find_u32_refs(info, target_va, sec_names=None):
    data = info["_data"]
    pat = struct.pack("<I", target_va)
    hits = []
    for s in info["sections"]:
        if sec_names and s["name"] not in sec_names:
            continue
        if s["rawsz"] == 0:
            continue
        blob = data[s["raw"]:s["raw"] + s["rawsz"]]
        pos = 0
        while True:
            idx = blob.find(pat, pos)
            if idx < 0:
                break
            if idx % 4 == 0:
                hits.append(s["va"] + idx)
            pos = idx + 4
    return hits


def resolve_skyrim_addrs(info):
    """Auto-discovers Skyrim runtime hook addresses directly from the PE image."""
    addrs = {
        "gamepad_enable": 0,
        "vt_hud": 0,
        "vt_favorites": 0,
        "imenu_render": 0,
    }
    if not info.get("ok") or not info.get("is_32") or info.get("has_bind"):
        return addrs

    # 1. bGamepadEnable Setting object in .data: {vtable, uint32_t value, const char *name}
    for str_va in _find_ascii_va(info, b"bGamepadEnable\x00"):
        for ref_va in _find_u32_refs(info, str_va, (".data",)):
            # Value sits 4 bytes before the name pointer, vtable 8 bytes before.
            vt = _u32(info, ref_va - 8)
            if vt and info["image_base"] <= vt < info["image_base"] + info["image_size"]:
                addrs["gamepad_enable"] = ref_va - 4
                break
        if addrs["gamepad_enable"]:
            break

    # 2. MSVC RTTI -> vtable for HUDMenu and FavoritesMenu (slot 6 = IMenu::Render)
    def find_vtable(rtti_name):
        for name_va in _find_ascii_va(info, rtti_name):
            td_va = name_va - 8  # TypeDescriptor {pVFTable, spare, name[]}
            for col_td_field in _find_u32_refs(info, td_va, (".rdata",)):
                col_va = col_td_field - 12  # CompleteObjectLocator {sig, offset, cdOffset, pTypeDescriptor, ...}
                sig = _u32(info, col_va)
                offset = _u32(info, col_va + 4)
                if sig != 0 or offset != 0:
                    continue
                for col_ptr_va in _find_u32_refs(info, col_va, (".rdata",)):
                    vt_va = col_ptr_va + 4
                    slot6 = _u32(info, vt_va + 24)
                    if slot6 and info["image_base"] <= slot6 < info["image_base"] + info["image_size"]:
                        return vt_va, slot6
        return 0, 0

    vt_hud, render_hud = find_vtable(b".?AVHUDMenu@@\x00")
    vt_fav, render_fav = find_vtable(b".?AVFavoritesMenu@@\x00")
    addrs["vt_hud"] = vt_hud
    addrs["vt_favorites"] = vt_fav
    if render_hud and (not render_fav or render_hud == render_fav):
        addrs["imenu_render"] = render_hud
    elif render_fav:
        addrs["imenu_render"] = render_fav

    return addrs


def find_game_exe(game_dir):
    """Finds the best usable 32-bit unpacked TESV executable in game_dir.

    Returns (info_dict, error_message).
    """
    if not os.path.isdir(game_dir):
        return None, f"directory not found: {game_dir}"

    bound_candidate = None
    bad_arch = None
    for name in EXE_CANDIDATES:
        p = find_ci(game_dir, name)
        if not p or not os.path.isfile(p):
            continue
        info = parse_pe(p)
        if not info["ok"]:
            continue
        if info["is_64"]:
            bad_arch = info
            continue
        if not info["is_32"]:
            bad_arch = info
            continue
        if info["has_bind"]:
            bound_candidate = info
            continue
        return info, None

    se = find_ci(game_dir, "SkyrimSE.exe")
    if se:
        return None, (
            f"Found {os.path.basename(se)} (64-bit DirectX 11 Skyrim Special/Anniversary Edition, e.g. GOG/Steam SE). "
            "This port requires 32-bit DirectX 9 Skyrim (2011 / Legendary Edition) TESV.exe."
        )
    if bad_arch:
        return None, (
            f"{os.path.basename(bad_arch['path'])} is not a 32-bit x86 PE executable "
            f"(machine={hex(bad_arch['machine'])}, magic={hex(bad_arch['magic'])})."
        )
    if bound_candidate:
        return None, (
            f"{os.path.basename(bound_candidate['path'])} is SteamStub-protected (.bind section). "
            "Unpack it with Steamless into TESV_unpacked.exe, or provide an already DRM-free/unpacked TESV.exe."
        )
    return None, (
        f"No TESV executable found in {game_dir} "
        "(expected TESV_unpacked.exe, TESV.exe.unpacked.exe, or DRM-free TESV.exe)."
    )


def emit_meta(exe_path, out_dir):
    info = parse_pe(exe_path)
    if not info["ok"]:
        sys.exit(f"error: {info['error']} ({exe_path})")
    if not info["is_32"]:
        sys.exit(f"error: {exe_path} is not a 32-bit x86 PE executable")
    if info["has_bind"]:
        sys.exit(f"error: {exe_path} is SteamStub-protected (.bind); unpack it first")

    addrs = resolve_skyrim_addrs(info)
    os.makedirs(out_dir, exist_ok=True)

    header_path = os.path.join(out_dir, "skyrim_build.h")
    with open(header_path, "w", newline="\n") as f:
        f.write(
            "/* Auto-generated by tools/skyrim_pe.py from the target TESV executable. */\n"
            "#pragma once\n"
            f"#define SKYRIM_BUILD_PE_TIMESTAMP 0x{info['timestamp']:08X}u\n"
            f"#define SKYRIM_BUILD_PE_ENTRY     0x{info['entry']:08X}u\n"
            f"#define SKYRIM_BUILD_PE_IMAGESIZE 0x{info['image_size']:08X}u\n"
            f"#define SKYRIM_BUILD_PE_TEXT_RVA  0x{info['text_rva']:08X}u\n"
            f"#define SKYRIM_BUILD_PE_TEXT_VSZ  0x{info['text_vsz']:08X}u\n"
            f"#define SKYRIM_ADDR_GAMEPAD_ENABLE 0x{addrs['gamepad_enable']:08X}u\n"
            f"#define SKYRIM_ADDR_IMENU_RENDER   0x{addrs['imenu_render']:08X}u\n"
            f"#define SKYRIM_ADDR_VT_HUD         0x{addrs['vt_hud']:08X}u\n"
            f"#define SKYRIM_ADDR_VT_FAVORITES   0x{addrs['vt_favorites']:08X}u\n"
        )

    props_path = os.path.join(out_dir, "skyrim_build.properties")
    with open(props_path, "w", newline="\n") as f:
        f.write(
            "# Auto-generated by tools/skyrim_pe.py\n"
            f"expectedExeTimestamp={info['timestamp']}\n"
            f"expectedExeEntry={info['entry']}\n"
            f"expectedExeImageSize={info['image_size']}\n"
            f"expectedExeSha1={info['sha1']}\n"
        )

    print(
        f"skyrim_pe: wrote {header_path} & {props_path} "
        f"(ts=0x{info['timestamp']:08x}, ep=0x{info['entry']:08x}, "
        f"gamepad=0x{addrs['gamepad_enable']:08x}, hud=0x{addrs['vt_hud']:08x}, "
        f"fav=0x{addrs['vt_favorites']:08x}, render=0x{addrs['imenu_render']:08x})"
    )


def check_dir(game_dir, extra_dir=None):
    errors = []
    warnings = []
    info, err = find_game_exe(game_dir)
    if err:
        errors.append(err)
    else:
        addrs = resolve_skyrim_addrs(info)
        print(f"[OK] EXE: {info['path']}")
        print(
            f"     PE32 x86-32 | DRM-free (no .bind) | ts=0x{info['timestamp']:08x} "
            f"ep=0x{info['entry']:08x} imgsz=0x{info['image_size']:08x} sha1={info['sha1'][:12]}"
        )
        print(
            f"     Resolved hooks: bGamepadEnable=0x{addrs['gamepad_enable']:08x} "
            f"VT_HUD=0x{addrs['vt_hud']:08x} VT_FAVORITES=0x{addrs['vt_favorites']:08x} "
            f"IMenu::Render=0x{addrs['imenu_render']:08x}"
        )
        if not addrs["gamepad_enable"]:
            warnings.append("bGamepadEnable address not auto-resolved (gamepad toggle will rely on SkyrimPrefs.ini)")

    for dll in DLL_NAMES:
        hit = find_dll(game_dir, dll, extra_dir)
        if not hit:
            errors.append(f"missing {dll} (32-bit x86; place in game folder or redist/)")
            continue
        dinfo = parse_pe(hit)
        if not dinfo["ok"] or not dinfo["is_32"]:
            errors.append(f"{hit} is not a 32-bit x86 DLL (must be 32-bit from SysWOW64 / DirectX Jun 2010)")
        else:
            print(f"[OK] DLL: {hit} (PE32 x86-32, sha1={dinfo['sha1'][:12]})")

    data_dir = find_ci(game_dir, "Data")
    if not data_dir or not os.path.isdir(data_dir):
        errors.append("missing Data/ directory")
    else:
        esm = find_ci(data_dir, "Skyrim.esm")
        if not esm:
            errors.append("missing Data/Skyrim.esm")
        else:
            print(f"[OK] Data: {esm}")
        hr = [f for f in os.listdir(data_dir) if f.lower().startswith("highrestexturepack")]
        if hr:
            warnings.append(
                "HighResTexturePack files detected in Data/ (~4.7 GB); consider omitting them on Android "
                "to save space and avoid 32-bit / RAM OOM crashes."
            )

    for w in warnings:
        print(f"[WARN] {w}")
    for e in errors:
        print(f"[MISSING/ERROR] {e}", file=sys.stderr)
    return 1 if errors else 0


def main():
    p = argparse.ArgumentParser(description="Inspect and validate Skyrim (2011) 32-bit PE files.")
    sub = p.add_subparsers(dest="cmd", required=True)

    s_exe = sub.add_parser("find-exe", help="Print path to usable unpacked PE32 TESV executable")
    s_exe.add_argument("game_dir")

    s_dll = sub.add_parser("find-dll", help="Print path to 32-bit DLL in game_dir, redist/, or extra_dir")
    s_dll.add_argument("game_dir")
    s_dll.add_argument("dll_name")
    s_dll.add_argument("extra_dir", nargs="?")

    s_meta = sub.add_parser("emit-meta", help="Generate gen/skyrim_build.h and gen/skyrim_build.properties")
    s_meta.add_argument("exe_path")
    s_meta.add_argument("out_dir")

    s_chk = sub.add_parser("check-dir", help="Validate a Skyrim game directory for building/running")
    s_chk.add_argument("game_dir")
    s_chk.add_argument("extra_dir", nargs="?")

    args = p.parse_args()
    if args.cmd == "find-exe":
        info, err = find_game_exe(args.game_dir)
        if err:
            sys.exit(err)
        print(info["path"])
    elif args.cmd == "find-dll":
        hit = find_dll(args.game_dir, args.dll_name, args.extra_dir)
        if not hit:
            sys.exit(f"missing {args.dll_name} in {args.game_dir}" + (f" or {args.extra_dir}" if args.extra_dir else ""))
        dinfo = parse_pe(hit)
        if not dinfo["ok"] or not dinfo["is_32"]:
            sys.exit(f"{hit} is not a 32-bit x86 DLL (must be 32-bit)")
        print(hit)
    elif args.cmd == "emit-meta":
        emit_meta(args.exe_path, args.out_dir)
    elif args.cmd == "check-dir":
        sys.exit(check_dir(args.game_dir, args.extra_dir))


if __name__ == "__main__":
    main()
