# Technical Optimizations (`v0.1` → `v0.30`), Benchmarks & Advanced Build

**Language / Idioma:** **English** · [Português (Brasil)](OTIMIZACOES_TECNICAS.md)

Complete engineering reference covering static recompilation, ARM64 runtime, DXVK Adreno 650 TBDR optimizations, native in-game features, Snapdragon 865 benchmarks, and the ThinLTO + PGO build pipeline.

---

## Optimization Summary (`v0.1` → `v0.30`)

### 1. Static Recompiler, XMM/x87 SSA, ARM64 ABI & Compilation (`v0.23` – `v0.28`)
- **XMM (NEON) & x87 SSA Promotion (`tools/lift.py`)**:
  - **2,870 SSE/XMM functions** in `TESV.exe` promoted to local NEON registers (`q0..q7`), eliminating memory loads/stores to `c->xmm[]` inside skinning, physics, and culling loops.
  - **12,176 functions / 225,781 x87 ops** in `TESV.exe` (+100,369 in `d3dx9_42.dll`) promoted via basic-block balanced stack analysis to local `double xst_0..xst_7` registers (`d0..d7` / `s0..s7`), eliminating `c->top` and `c->st[]` traffic.
- **ARM64 Fixed-Register ABI + SSA Locals (`reg_abi_arm64.S`, `lift_prelude.h`)**:
  - `x20..x28` carry `CPU*`, `MEM`, and `eax..esi` across all **90,390 lifted functions** using `__attribute__((preserve_none))`.
  - Inside each function, `eax..esi` operate as pure SSA locals (unlocking LLVM LICM, GVN, CSE, and auto-vectorization).
  - Out-of-line trampolines (`rt_call_bridge`, `rt_thunk_bridge`, `rt_ic2_miss_bridge`) keep generated code compact.
- **Pointer-Invariant `LOOP_BARRIER()` (-92.9%)**: reduced from 56,043 → 9,277 → **3,974 sites**, unlocking loop optimizations and NEON vectorization.
- **Inline Win32 APIs (`call` + `jmp [iat]`) & Direct 3-State Futex `CRITICAL_SECTION` (`kernel32.c`, `lift.py`)**:
  - Direct inlining of `Interlocked*`, `TlsGetValue`, `GetCurrentThreadId`, `GetLastError`, `SetLastError`, `GetTickCount`, `QueryPerformanceCounter`, `RDTSC` (`cntvct_el0`), and `Enter/Leave/TryEnterCriticalSection` (including tail-thunks `jmp [iat]`).
  - `CRITICAL_SECTION` rewritten on top of Linux 3-state futexes directly in guest memory (uncontended `casa`/`swpl` LSE in 1 instruction), removing `cs_get()` and `pthread_mutex_t` overhead.
- **Native ARMv8.2-A HLEs (`runtime/skyrim_hle_lifted.c`, `kernel32.c`, `xaudio2.c`)**:
  - Real PGO hotspots rewritten in native C/ARM64: `strcat_s`, `strcpy_s`, `_stricmp`, `strcmp` (NEON), `memcpy_s`, `BSCRC16`, `BSCRC32_mapped`, path normalizer, atomic `BSFixedString` (`casal` LSE), 64-bit array search, `_getptd`/`_getptd_noexit`, `BSCRC32` (`CRC32B`), `NiPoint3::Dot` (FMA), libc NEON `memset`/`memcpy`/`memmove`, native `libz`, single-pass `vfs_hash_ci`, and NEON `wma_append_frames`.
- **ThinLTO + On-Device PGO + ExtTSP + `--symbol-ordering-file` (`tools/gen_symbol_order.py`)**:
  - Targets **ARMv8.2-A** (`-march=armv8.2-a+crc+lse+rcpc+dotprod+fp16 -mtune=cortex-a77`), `-fno-plt`, `-fvisibility=hidden`, `--gc-sections`, `--icf=safe`, `--pack-dyn-relocs=android+relr`, and `-Oz` on cold DLL modules.
  - Real on-device PGO capture (**101,495 functions**, **323.6B executions**) + LLD symbol ordering (`main_order.txt` 34,683 + `dxvk_order.txt` 1,380) packing hot code contiguously at the front of `.text` for Cortex-A77 L1i/iTLB locality.

### 2. Graphics Pipeline, Adreno 650 TBDR, DXVK-Async & Qualcomm SGSR v1 (`v0.21` – `v0.28`)
- **Adreno 650 TBDR Render Pass Optimizations (`dxvk_renderpass.*`, `dxvk_context.cpp`, `d3d9_swapchain.cpp`, `d3d9_device.h`)**:
  - Automatic `VK_ATTACHMENT_STORE_OP_DONT_CARE` on read-only depth/stencil passes (avoids writing depth tiles back to LPDDR5).
  - Upstream DXVK 1.9.2 stencil-aspect fixes (`loadAspects |= STENCIL_BIT`, `discardAspects & STENCIL_BIT`) + `D24X8` over `D24_UNORM_S8_UINT` stencil discard enabling **Hardware Fast Clear + LRZ**.
  - Explicit backbuffer discard under `D3DSWAPEFFECT_DISCARD` after `Present()` + KGSL submit batching (`MinFlushIntervalUs=3500`, `MaxPendingSubmits=3`).
- **Inline `RecursiveSpinlock` via `tpidr_el0` (`sync_recursive.h`)**: 1-cycle `mrs tpidr_el0` + LSE `casa` in 4 instructions for `D3D9DeviceEx::LockDevice()`.
- **DXVK-Async & Pipeline Cache Bootstrap (`DriverManager.java`)**: lock-free `vkCreateGraphicsPipelines()`, 3 compiler threads on Little cores, periodic `VkPipelineCache` flush (20s + `onPause`), and pre-warmed cache bootstrap.
- **Pre-Present Frame Metronome (`util_fps_limiter.cpp`)**: symmetric drift-compensated pacing before `vkQueuePresentKHR` + live updates via `dxvk_set_target_fps()`.
- **Qualcomm SGSR v1 (`dxvk_present_frag_sgsr.frag`, `dxvk_swapchain_blitter.cpp`)**: native 1-pass spatial upscaler with live toggling via `dxvk_set_sgsr()`.
- **Optimized D3D9 Bridge (`runtime/d3d9_bridge.*`)**: inline `com_host()`, complete D3D9 shadow state cache, O(1) lock-free `BufMeta` VB/IB fast-lock, `D3DLOCK_DISCARD` zero-memset fast path, and `shadow_end` high-water mark (`g_fast_shadow_hi`).
- **Visual & Driver Fixes**: FP16 relaxed-precision shaders, NPC FaceGen glitch fix, weapon-swing blue trail fix, sleep/resume swapchain recovery, `MAILBOX` VSync, `libadrenotools` Adreno/Turnip loader, KGSL 305 MHz clock-lock guard, and Android ADPF.

### 3. Runtime, Memory, RT Audio & VFS (`v0.19` – `v0.25`)
- **Dispatch & Memory**: 32K 2-way global dispatch cache + 2-entry polymorphic inline cache (`CALL_IC2`), thread-local lock-free slab allocator (`runtime/heap.c`), 1+3+4 core affinity tuning, `Spinlock` (24 iters), and `clock_nanosleep`.
- **AAudio RT + 5.1 NEON Mixer + xWMA FFmpeg (`runtime/xaudio2.c`)**: low-latency direct callback, DSP de-clicking, instant mute, and full `wmav1/wmav2/wmapro` decoding.
- **VFS `mmap` + Persistent Index (`runtime/kernel32.c`, `ModManager.java`)**: `.bsa`/`.esm` mapping, binary `port/vfs_cache.bin`, single-pass `vfs_hash_ci`, `.nomedia`, and automatic FOMOD module splitting.

### 4. Native In-Game Features (`v0.29` – `v0.30`)
- **In-Game Quick Menu & Isolated `:game` Process (`InGameMenuOverlay.java`, `runtime/ingame_menu.cpp`, `AndroidManifest.xml`)**: runs `SkyrimActivity` in `android:process=":game"` for clean Return-to-Launcher exit with automatic `F5` Quicksave polling, `VkPipelineCache` flush, and cross-process config sync (`ingame_sync.properties`).
- **Native ARM64 Target Lock-On (`runtime/lockon.cpp`, `runtime/touch.cpp`, `runtime/input.c`)**: direct `MEM` access on the main thread (`PlayerCharacter`, `PlayerCamera`, `ThirdPersonState`, `ProcessLists`, `g_handleTable`, `MenuManager`, `WorldToCam`), teammate exclusion, combat prioritization, creature bounding-box torso height, smooth FPS-independent camera tracking, Right Stick target switching, and D3D9 3D projected reticle.

---

## Measured Performance (Snapdragon 865 / Adreno 650)

Measured on a **Snapdragon 865 / Adreno 650** device (Android 13, 1920×1080 120 Hz OLED) in the open 3D world outside Whiterun with **unlocked FPS** (system Adreno driver, `FP16=on`):

| Preset / Version (Open World 3D, Unlocked FPS) | Measured Result | Notes |
|---|---|---|
| `540p Low` + HWC (`v0.25`) | **53.1 FPS (18.8 ms)** | vs 48.8 FPS baseline (pre-PGO CPU gain) |
| `540p Low` + **Qualcomm SGSR v1** (`v0.25`) | **54.0 FPS (18.6 ms)** | Crisp 1080p upscale at ~0 FPS cost |
| `720p Balanced` + HighRes packs + UI/translation mods (`v0.27 ULTRA`) | **43.3 FPS avg (p50 16.66 ms / p99 33.34 ms)** | Main Thread at **34–44% CPU** (3.5% in Main Menu) |
| System Adreno vs Turnip (`720p Balanced`) | **45.4 FPS** vs 30.8 FPS | System Adreno driver +47% faster |

---

## Advanced Build (ThinLTO + On-Device PGO + ExtTSP)

```sh
# 1) Instrumented build to collect real gameplay profile on your device
cd android
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3 -PlbPgoGen=ON
adb install -r app/build/outputs/apk/debug/app-debug.apk

# 2) Play ~60s in open world (watchdog writes cache/sky_*.profraw),
#    pull, merge, and generate LLD symbol ordering files:
llvm-profdata merge -output=../pgo/skyrim.profdata sky_*.profraw
python3 ../tools/gen_symbol_order.py --profdata ../pgo/skyrim.profdata \
  --llvm-profdata llvm-profdata --out-main ../pgo/main_order.txt --out-dxvk ../pgo/dxvk_order.txt

# 3) Final ThinLTO + PGO + ExtTSP + --symbol-ordering-file build
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3 \
  -PlbThinLto=ON -PlbPgoUse=../pgo/skyrim.profdata
```

### Diagnostic Switches (`<game-folder>/port/save/`)

| Empty file | Effect |
|---|---|
| `singlecore.txt` | Runs all guest threads on a single CPU core (useful for isolating concurrency issues). |
| `allcores.txt` | Disables 1+3+4 core affinity and allows all cores. |
| `noprof.txt` | Disables the sampling profiler output in `log.txt`. |

---

← [Back to Main Page](../README.md) · [How It Works](HOW_IT_WORKS.md)
