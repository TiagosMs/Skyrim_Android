#!/usr/bin/env python3
"""Generate LLD --symbol-ordering-file lists from an LLVM .profdata profile.

Packs hot functions tightly at the start of .text in descending execution-count
order to minimize Cortex-A77 L1i (64 KB) and iTLB (48-entry) cache misses.
"""
import argparse
import os
import re
import subprocess
import sys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--profdata", default="pgo/skyrim.profdata")
    ap.add_argument("--llvm-profdata", default="llvm-profdata")
    ap.add_argument("--out-main", default="pgo/main_order.txt")
    ap.add_argument("--out-dxvk", default="pgo/dxvk_order.txt")
    ap.add_argument("--min-count", type=int, default=1)
    args = ap.parse_args()

    if not os.path.isfile(args.profdata):
        sys.exit(f"profdata not found: {args.profdata}")

    cmd = [args.llvm_profdata, "show", "--all-functions", "--counts", args.profdata]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, text=True, errors="replace")

    sym_scores = {}  # symbol -> max(fn_count, max_block_count)
    cur_sym = None
    cur_score = 0

    def flush():
        nonlocal cur_sym, cur_score
        if cur_sym and cur_score >= args.min_count:
            # Strip LLVM static-file prefix (e.g. "/path/foo.c;bar" or "foo.c:bar" -> "bar")
            name = cur_sym.split(";")[-1].split(":")[-1].strip()
            if name and not name.startswith("__") and " " not in name:
                if cur_score > sym_scores.get(name, 0):
                    sym_scores[name] = cur_score
        cur_sym = None
        cur_score = 0

    re_fn = re.compile(r"^  ([^:]+(?::[^:]+)?):$")
    re_fc = re.compile(r"^\s+Function count:\s+(\d+)")
    re_bc = re.compile(r"^\s+Block counts:\s+\[([^\]]+)\]")

    for line in proc.stdout:
        m = re_fn.match(line)
        if m:
            flush()
            cur_sym = m.group(1)
            continue
        if cur_sym is None:
            continue
        m = re_fc.match(line)
        if m:
            v = int(m.group(1))
            if v > cur_score:
                cur_score = v
            continue
        m = re_bc.match(line)
        if m:
            for tok in m.group(1).split(","):
                tok = tok.strip()
                if tok.isdigit():
                    v = int(tok)
                    if v > cur_score:
                        cur_score = v

    flush()
    proc.wait()
    if proc.returncode != 0:
        sys.exit(f"llvm-profdata exited with {proc.returncode}")

    ranked = sorted(sym_scores.items(), key=lambda kv: (-kv[1], kv[0]))
    main_syms = []
    dxvk_syms = []
    for name, _ in ranked:
        if name.startswith("_ZN4dxvk") or name.startswith("_ZNK4dxvk") or "4dxvk" in name or "4Dxvk" in name or "4D3D9" in name or "4Dxso" in name:
            dxvk_syms.append(name)
        else:
            main_syms.append(name)

    os.makedirs(os.path.dirname(os.path.abspath(args.out_main)), exist_ok=True)
    with open(args.out_main, "w") as f:
        f.write("\n".join(main_syms) + "\n")
    with open(args.out_dxvk, "w") as f:
        f.write("\n".join(dxvk_syms) + "\n")

    print(f"wrote {len(main_syms)} symbols -> {args.out_main}")
    print(f"wrote {len(dxvk_syms)} symbols -> {args.out_dxvk}")
    print("top 10 main:", main_syms[:10])
    print("top 10 dxvk:", dxvk_syms[:10])


if __name__ == "__main__":
    main()
