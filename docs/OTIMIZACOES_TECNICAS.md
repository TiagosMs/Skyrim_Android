# Documentação Técnica, Otimizações (`v0.1` → `v0.30`) & Compilação

Referência técnica completa para desenvolvedores e usuários avançados com todas as otimizações de recompilação estática, runtime ARM64, DXVK TBDR, recursos nativos, benchmarks medidos no Snapdragon 865 e pipeline de build ThinLTO + PGO.

---

## Histórico Técnico de Otimizações (`v0.1` → `v0.30`)

### 1. Recompilador Estático, SSA XMM/x87, ABI ARM64 & Compilação (`v0.23` – `v0.28`)
- **Promoção SSA de XMM (NEON) e x87 (`tools/lift.py`)**:
  - **2.870 funções SSE/XMM** em `TESV.exe` promovidas para registradores locais NEON (`xmm0..xmm7` em `q0..q7`), eliminando acessos em memória a `c->xmm[]` dentro de loops de skinning/física/culling.
  - **12.176 funções / 225.781 operações x87** em `TESV.exe` (+100.369 em `d3dx9_42.dll`) promovidas via análise balanceada por bloco básico para variáveis locais `double xst_0..xst_7` (`d0..d7` / `s0..s7`), eliminando acessos a `c->top` e `c->st[]`.
- **ABI ARM64 de Registradores Fixos + Locais SSA (`reg_abi_arm64.S`, `lift_prelude.h`)**:
  - `x20..x28` carregam `CPU*`, `MEM` e `eax..esi` através de todas as **90.390 funções levantadas** com `__attribute__((preserve_none))`, eliminando spills/reloads em memória entre chamadas guest.
  - Dentro de cada função, `eax..esi` operam como variáveis locais SSA puras (desbloqueando LICM, GVN, CSE e vetorização do LLVM e evitando bugs de especulação do Clang 21 em registradores reservados).
  - Trampolins out-of-line (`rt_call_bridge`, `rt_thunk_bridge`, `rt_ic2_miss_bridge`) centralizam chamadas de host/thunk/IC-miss, reduzindo o tamanho do código gerado.
- **`LOOP_BARRIER()` Pointer-Invariant (-92,9%)**: reduzido de 56.043 → 9.277 → **3.974 pontos** (mantido apenas em loops com cargas compartilhadas de endereço invariante), liberando otimizações de loop e vetorização NEON.
- **Win32 APIs Inline (`call` + `jmp [iat]`) & CriticalSection Futex Direto (`kernel32.c`, `lift.py`)**:
  - Eliminação de dead-flags e inlining direto tanto em `call` quanto em tail-thunks `jmp [iat]` (~2,88B chamadas em `shim_InterlockedCompareExchange` eliminadas) para `Interlocked*`, `TlsGetValue`, `GetCurrentThreadId`, `GetLastError`, `SetLastError`, `GetTickCount`, `QueryPerformanceCounter`, `RDTSC` (`cntvct_el0`) e `Enter/Leave/TryEnterCriticalSection`.
  - `CRITICAL_SECTION` reescrita sobre **futex Linux 3-estados direto** na memória guest (292 `EnterCS` + 380 `LeaveCS` inline em 1 `casa`/`swpl` LSE sem contenção), eliminando 100% do overhead de `cs_get()` (716M) e `pthread_mutex_t`.
- **HLE Nativo ARMv8.2-A (`runtime/skyrim_hle_lifted.c`, `kernel32.c`, `xaudio2.c`)**:
  - Hotspots reais do PGO convertidos para C/ARM64 nativo: `strcat_s` (`0xF5372D`, 4,44B), `strcpy_s` (`0xF52394`, 3,84B), `_stricmp` (`0xF52591`, 3,70B), `BSCRC16` (`0xA50620`, 2,81B), `BSCRC32_mapped` (`0xA4A4E0`, 2,66B), normalizador de caminhos (`0xA42400`, 2,65B), `strcmp` NEON (`0xF5D180`, 2,10B), `BSFixedString` atômico com `casal` LSE (`0xA51C20`/`0xA50A30`/`0xA511B0`/`0xA50D50`, ~5,9B + elimina 1,76B thunks `InterlockedCompareExchange`), busca em array 64-bit (`0x8B57F0`, 1,84B), `memcpy_s` (`0xF52317`, 1,17B) e `_getptd`/`_getptd_noexit` (`0xF5D79F`/`0xF5D818`, ~3,0B).
  - `BSCRC32` (`0xD6AD70`) via instrução **`CRC32B`**, `NiPoint3::Dot` (`0x472550`) com **FMA ARM64**, `memset`/`memcpy`/`memmove` via **libc NEON**, `zlib 1.2.3` via **`libz` nativa**, `vfs_hash_ci` em passagem única (1,29B) e `wma_append_frames` vetorizado em NEON `vst2q_f32` (1,64B).
- **ThinLTO + PGO Real On-Device + ExtTSP + `--symbol-ordering-file` (`tools/gen_symbol_order.py`)**:
  - Compilação para **ARMv8.2-A** (`-march=armv8.2-a+crc+lse+rcpc+dotprod+fp16 -mtune=cortex-a77`), `-fno-plt`, `-fvisibility=hidden`, `--gc-sections`, `--icf=safe`, `--pack-dyn-relocs=android+relr` e `-Oz` nos módulos frios (`d3dx9`, `bink`, `x3da`).
  - Perfilamento PGO real em Whiterun 3D (**101.495 funções**, **323,6 bilhões** de execuções) + ordenação de símbolos LLD (`main_order.txt` 34.683 + `dxvk_order.txt` 1.380) maximizando hits em L1i (64 KB) e iTLB no Cortex-A77.

### 2. Pipeline Gráfico, Adreno TBDR, DXVK-Async & Qualcomm SGSR v1 (`v0.21` – `v0.28`)
- **Otimização TBDR Adreno 650 no DXVK (`dxvk_renderpass.*`, `dxvk_context.cpp`, `d3d9_swapchain.cpp`, `d3d9_device.h`)**:
  - `VK_ATTACHMENT_STORE_OP_DONT_CARE` automático em render passes com depth/stencil read-only (evita gravar tiles de 3,6 MB de volta na LPDDR5).
  - Correção de bugs upstream DXVK 1.9.2 (`loadAspects |= VK_IMAGE_ASPECT_STENCIL_BIT` e `discardAspects & VK_IMAGE_ASPECT_STENCIL_BIT`) + correção de aspect stencil em `D24X8` sobre `D24_UNORM_S8_UINT`, liberando **Hardware Fast Clear + LRZ** (`VK_IMAGE_LAYOUT_UNDEFINED`).
  - Descarte explícito do backbuffer sob `D3DSWAPEFFECT_DISCARD` após `Present()` (`LOAD_OP_DONT_CARE` no próximo quadro) e batching KGSL (`MinFlushIntervalUs=3500`, `MaxPendingSubmits=3`).
- **`RecursiveSpinlock` Inline via `tpidr_el0` (`sync_recursive.h`)**: `mrs tpidr_el0` (1 ciclo) + `casa` LSE inline em 4 instruções no ARM64, eliminando ~1,96B chamadas a `this_thread::get_id()` / `RecursiveSpinlock::lock/unlock`.
- **DXVK-Async & Bootstrap de Cache (`DriverManager.java`)**: compilação assíncrona nos 3 compiler threads (núcleos Little), `vkCreateGraphicsPipelines()` **lock-free**, gravação periódica do `VkPipelineCache` (20s + `onPause`) e suporte a bootstrap automático de `assets/skyrim.dxvk-cache`.
- **Metrônomo Pré-Present (Frame Pacing 30/40/60 FPS)**: `FpsLimiter::delay` executado **antes** de `vkQueuePresentKHR` com compensação simétrica de desvio (alinhado 4:1 a 120 Hz) e controle ao vivo via `dxvk_set_target_fps()`.
- **Qualcomm SGSR v1 (`dxvk_present_frag_sgsr.frag`, `dxvk_swapchain_blitter.cpp`)**: shader SPIR-V nativo 1-pass com alternância ao vivo via `dxvk_set_sgsr()`.
- **D3D9 Bridge Otimizada (`runtime/d3d9_bridge.*`, `runtime/hud_screen.cpp`)**:
  - `com_host()` inline, cache shadow completo de estado D3D9 (`RenderState`, `SamplerState`, `Texture`, `TextureStageState`, `StreamSource`, `Indices`, `VertexDeclaration`, shaders, `Viewport`, `ScissorRect` e constantes VS/PS).
  - **Fast-Lock O(1) Lock-Free (`BufMeta`)**: cache do tamanho de VB/IB no `CreateVertex/IndexBuffer` (elimina `GetDesc()` no `Lock()`), slot rápido inline sem mutex `g_shadow_lock` em 99,9% dos pares `Lock`/`Unlock`, dispensa `memset` em `D3DLOCK_DISCARD` completo e `shadow_end` com high-water mark (`g_fast_shadow_hi`, -97% de varreduras).
- **Correções Visuais & Drivers**: shaders FP16 (`relaxed precision`), correção de glitch facial (FaceGen), rastro azul de ataque (preservação alpha HDR/depth), sleep/resume de swapchain, VSync `MAILBOX`, `libadrenotools` (Adreno/Turnip `.zip`), proteção KGSL 305 MHz e ADPF.

### 3. Runtime, Memória, Áudio RT & VFS (`v0.19` – `v0.25`)
- **Despacho Polimórfico**: cache global 32K 2-way + inline cache polimórfico de 2 entradas (`CALL_IC2`).
- **Heap Slab Lock-Free por Thread (`runtime/heap.c`)**: blocos `<= 512 B` com proteção `F_CACHED`.
- **Afinidade 1+3+4 (`runtime/kernel32.c`, `sync_spinlock.h`)**: Main/Render (`nice -8`) e DXVK CS/Submit (`nice -4`) no cluster rápido (`cpu4-7`); workers em `0-7`; compiladores/watchdog nos núcleos Little (`cpu0-3`); `Spinlock` 200 → 24 iterações; `Sleep` via `clock_nanosleep`.
- **AAudio RT + Mixer 5.1 NEON + xWMA FFmpeg (`runtime/xaudio2.c`)**: baixa latência, de-clicking DSP, mudo instantâneo sem pausar clock e decodificação completa `wmav1/wmav2/wmapro`.
- **VFS `mmap` + Cache Persistente (`runtime/kernel32.c`, `ModManager.java`)**: `.bsa`/`.esm` via `mmap`, índice binário `port/vfs_cache.bin`, `vfs_hash_ci` single-pass, `.nomedia` automático e detecção/divisão FOMOD.

### 4. Recursos Nativos In-Game (`v0.29` – `v0.30`)
- **Menu Rápido In-Game & Processo Isolado `:game` (`InGameMenuOverlay.java`, `runtime/ingame_menu.cpp`, `AndroidManifest.xml`, `v0.29`)**:
  - `SkyrimActivity` executa em `android:process=":game"`, permitindo encerramento limpo ao voltar ao `LauncherActivity` sem estado nativo residual.
  - Hooks ao vivo: `dxvk_set_target_fps`, `dxvk_set_sgsr`, `d3d9_set_target_fps`, `touch_set_fps_overlay`, `touch_set_controls`, `xaudio2_set_muted`, `input_set_*`, `lockon_set_enabled`.
  - **Salvar e Sair p/ Launcher**: injeta `F5` (Quicksave), monitora `mtime` de `.ess` em `Saves/` + flush de 400 ms, chama `dxvk_save_pipeline_cache()`, sincroniza configurações via `port/save/ingame_sync.properties` e encerra apenas `:game`.
- **Lock-On Nativo ARM64 (`runtime/lockon.cpp`, `runtime/touch.cpp`, `runtime/input.c`, `v0.30`)**:
  - Opera direto na memória `MEM` de `TESV.exe` 1.9.32.0.8 na thread principal (`g_thePlayer` `0x01B2E8E4`, `PlayerCamera` `0x012E7288`, `ThirdPersonState` `+0x90`/`+0xAC`/`+0xB0`, `ProcessLists` `0x012E32E8`, `g_handleTable` `0x01310638`, `MenuManager` `0x012E3548`, `g_worldToCamMatrix` `0x01B3EA10`).
  - Verifica `Actor::IsDead`, `Actor::IsInCombat`, `IsPlayerTeammate` (`+0x7C >> 26`), altura real da bounding box (`ActorProcessManager->middle->bound`), suavização exponencial independente de FPS, troca de alvo com stick direito, auto-switch ao abater inimigo e mira D3D9 3D projetada em `touch_draw()`.
- **Seletor de Câmera 3ª Pessoa (`LauncherActivity.java`, `InGameMenuOverlay.java`, `v0.30`)**: grava presets `[Camera]` + `[Combat]` no `Skyrim.ini` (*Vanilla*, *Ação Moderna / Witcher*, *God of War*, *Souls / Elden Ring*).

---

## Desempenho Medido (Snapdragon 865 / Adreno 650)

Testado em **MANGMI Pocket_Max** (Snapdragon 865, Adreno 650, Android 13, 1920×1080 120 Hz OLED) na cena 3D aberta fora de Whiterun com **FPS desbloqueado** (driver do sistema Adreno, `FP16=on`):

| Preset / Versão (Whiterun 3D, FPS livre) | Desempenho Medido | Observação |
|---|---|---|
| `540p Baixo` + HWC (`v0.25`) | **53,1 FPS (18,8 ms)** | vs 48,8 FPS na v0.24 (ganho puro de CPU pré-PGO) |
| `540p Baixo` + **Qualcomm SGSR v1** (`v0.25`) | **54,0 FPS (18,6 ms)** | Upscale 1080p nítido com custo ~0 FPS |
| `720p Equilibrado` + HighRes01-03 + SkyUI + PT-BR (`v0.27 ULTRA`) | **43,3 FPS méd (p50 16,66 ms / p99 33,34 ms)** | Main Thread em **34–44% CPU** (3,5% no Menu) |
| Adreno Sistema vs Turnip (`720p Equilibrado`) | **45,4 FPS** vs 30,8 FPS | Driver Adreno do sistema +47% mais rápido |

---

## Compilação Avançada (ThinLTO + PGO + ExtTSP)

### Requisitos
- **Stage 1 (Lifting — Linux/WSL):** Python 3.10+, `capstone==5.0.9`, `pefile==2024.8.26` (`unicorn==2.0.1.post1` apenas para `tools/difftest.py`).
- **Stage 2 (APK — Linux/macOS/Windows):** JDK 17+, Android SDK Platform 34, Build-Tools 34, CMake 3.22.1, **NDK r29 (`29.0.14206865`)** com Clang 21.

### 1. Gerar o código recompilado (`gen/`)
Coloque `TESV.exe` (ou `TESV_unpacked.exe`), `d3dx9_42.dll`, `binkw32.dll` e `X3DAudio1_7.dll` na pasta `GAME/` e execute:

```sh
LIFT_GAME=skyrim tools/regen_gen.sh GAME
```

### 2. Build padrão (ARM64 Fixed-Reg ABI + SGSR v1 + Lock-On + In-Game Menu)
```sh
cd android
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3
```
*(O APK é gerado em `android/app/build/outputs/apk/debug/app-debug.apk`. Mesmo na variante `debug`, o código nativo é compilado em `CMAKE_BUILD_TYPE=Release`.)*

### 3. Build Completo com ThinLTO + PGO On-Device + Ordenação LLD
```sh
# 1) Build instrumentado para coletar perfil real no aparelho
cd android
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3 -PlbPgoGen=ON
adb install -r app/build/outputs/apk/debug/app-debug.apk

# 2) Jogue ~60s em mundo aberto (o watchdog grava cache/sky_*.profraw),
#    extraia, mescle o perfil e gere os arquivos de ordenação de símbolos LLD:
llvm-profdata merge -output=../pgo/skyrim.profdata sky_*.profraw
python3 ../tools/gen_symbol_order.py --profdata ../pgo/skyrim.profdata \
  --llvm-profdata llvm-profdata --out-main ../pgo/main_order.txt --out-dxvk ../pgo/dxvk_order.txt

# 3) Build final com ThinLTO + PGO + ExtTSP + --symbol-ordering-file
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3 \
  -PlbThinLto=ON -PlbPgoUse=../pgo/skyrim.profdata
```

### Build Desktop (Linux x86-64, para debug)
`desktop/build.sh` gera `build/lb` (requer `clang`, `cmake`, `ninja`, SDL2 e Vulkan dev). Execute com `build/lb GAME_DIR SAVE_DIR`.

---

## Switches de Diagnóstico (`<pasta-do-jogo>/port/save/`)

| Arquivo vazio | Efeito |
|---|---|
| `singlecore.txt` | Executa todas as threads guest em 1 núcleo (útil para isolar bugs de concorrência). |
| `allcores.txt` | Desativa a afinidade 1+3+4 e libera todos os núcleos. |
| `noprof.txt` | Desativa o profiler de amostragem no `log.txt`. |

---

← [Voltar para a página principal](../README.md) · [Guia para Leigos](COMO_FUNCIONA.md) · [Guia Visual de Câmeras](CAMERA_3A_PESSOA.md)
