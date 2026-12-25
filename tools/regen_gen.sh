#!/bin/sh
# Regenerates gen/ (recompiled C) from your own Skyrim (2011, 32-bit) files.
# Usage: tools/regen_gen.sh GAME_DIR [DLL_DIR]
#
# GAME_DIR must contain an unpacked/DRM-free 32-bit TESV executable
# (TESV_unpacked.exe, TESV.exe.unpacked.exe, or DRM-free TESV.exe without
# SteamStub), plus binkw32.dll, d3dx9_42.dll and X3DAudio1_7.dll (either in
# GAME_DIR, GAME_DIR/redist, or optional DLL_DIR).
# Needs Python 3.10+: pip install capstone==5.0.9 pefile==2024.8.26
set -e
G=$(cd "${1:?usage: tools/regen_gen.sh GAME_DIR [DLL_DIR]}" && pwd)
EXTRA=""
if [ -n "${2:-}" ]; then
    EXTRA=$(cd "$2" && pwd)
fi
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

PYTHON="${PYTHON:-python3}"
EXE=$("$PYTHON" tools/skyrim_pe.py find-exe "$G")
D3DX=$("$PYTHON" tools/skyrim_pe.py find-dll "$G" d3dx9_42.dll ${EXTRA:+"$EXTRA"})
BINK=$("$PYTHON" tools/skyrim_pe.py find-dll "$G" binkw32.dll ${EXTRA:+"$EXTRA"})
X3DA=$("$PYTHON" tools/skyrim_pe.py find-dll "$G" X3DAudio1_7.dll ${EXTRA:+"$EXTRA"})

echo "Using EXE:  $EXE"
echo "Using D3DX: $D3DX"
echo "Using BINK: $BINK"
echo "Using X3DA: $X3DA"

mkdir -p analysis gen
"$PYTHON" tools/skyrim_pe.py emit-meta "$EXE" gen

export LIFT_GAME=skyrim
# discover.py imports peimg.py from tools/, so run it from there.
(cd tools && "$PYTHON" discover.py "$EXE" ../analysis/functions.json)
(cd tools && "$PYTHON" discover.py "$D3DX" ../analysis/functions_d3dx.json 08000000)
(cd tools && "$PYTHON" discover.py "$BINK" ../analysis/functions_bink.json 09000000)
(cd tools && "$PYTHON" discover.py "$X3DA" ../analysis/functions_x3da.json 0A000000)
"$PYTHON" tools/lift.py "$EXE" analysis/functions.json gen exe
"$PYTHON" tools/lift.py "$D3DX" analysis/functions_d3dx.json gen d3dx9 08000000
"$PYTHON" tools/lift.py "$BINK" analysis/functions_bink.json gen bink 09000000
"$PYTHON" tools/lift.py "$X3DA" analysis/functions_x3da.json gen x3da 0A000000
echo "gen/ is ready"
