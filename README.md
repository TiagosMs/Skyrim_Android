# The Elder Scrolls V: Skyrim (2011) para Android — APEX Fork

<div align="center">

[![Version](https://img.shields.io/badge/Vers%C3%A3o-0.26%20APEX-c9a45c?style=for-the-badge)](https://github.com/TiagosMs/Skyrim_Android)
[![Arch](https://img.shields.io/badge/ARM64-ARMv8.2--A%20NEON-2e7d32?style=for-the-badge)]()
[![Graphics](https://img.shields.io/badge/Vulkan%201.1-DXVK%20%2B%20SGSR%20v1-1565c0?style=for-the-badge)]()
[![Build](https://img.shields.io/badge/Toolchain-Clang%2021%20ThinLTO%20%2B%20PGO-6a1b9a?style=for-the-badge)]()

**Fork pessoal altamente otimizado para portáteis e smartphones Android ARM64 (foco em Snapdragon 865 / Adreno 650), baseado na recompilação estática original de [@ttom795](https://github.com/ttom795).**

</div>

---

## Créditos ao Criador Original

Este projeto é um **fork pessoal** de **[ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android)**, criado por **[@ttom795](https://github.com/ttom795)**.

Todo o mérito pela arquitetura fundamental — incluindo a recompilação estática de x86-32 para ARM64 (`TESV.exe`, `d3dx9_42.dll`, `binkw32.dll`, `X3DAudio1_7.dll`), o runtime Win32/D3D9, a integração com `dxvk-native` e o port original para Android — pertence ao criador original.

- Repositório original: [github.com/ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android)
- Discord da comunidade original: [discord.gg/df3cK2JCqs](http://discord.gg/df3cK2JCqs)
- Histórico original de versões: [RELEASES.md](RELEASES.md)
- Vídeos originais do criador: [Showcase 1](https://www.youtube.com/watch?v=DydEO4N8CJk) · [Showcase 2](https://www.youtube.com/watch?v=gk-1AfMn948)

> **Importante:** Este repositório **não contém** nenhum arquivo, executável ou dado do jogo. Você precisa fornecer sua própria cópia de PC de *The Elder Scrolls V: Skyrim* (2011 / Legendary Edition, 32-bit).

---

## Tudo que Otimizamos e Adicionamos neste Fork (`v0.1` → `v0.26 APEX`)

### 1. Recompilador Estático, ABI ARM64 & Compilação (`v0.23` – `v0.25 APEX`)
- **ABI ARM64 de Registradores Fixos + Locais SSA (`reg_abi_arm64.S`, `lift_prelude.h`)**:
  - `x20..x28` carregam `CPU*`, `MEM` e `eax..esi` através de todas as **90.390 funções levantadas** com `__attribute__((preserve_none))`, eliminando spills/reloads em memória entre chamadas guest.
  - Dentro de cada função, `eax..esi` operam como variáveis locais SSA puras (desbloqueando LICM, GVN, CSE e vetorização do LLVM e evitando bugs de especulação do Clang 21 em registradores reservados).
  - Trampolins out-of-line (`rt_call_bridge`, `rt_thunk_bridge`, `rt_ic2_miss_bridge`) centralizam chamadas de host/thunk/IC-miss, reduzindo drasticamente o tamanho do código gerado.
- **`LOOP_BARRIER()` Inteligente (-83,4%)**: reduzido de 56.043 para 9.277 pontos (mantido apenas em spin-waits reais), liberando otimizações de loop e vetorização NEON em loops computacionais e de skinning.
- **Análise de Dead-Flags & Win32 APIs Inline**: eliminação de cálculos redundantes de flags x86 e **4.032 sites inline** diretos para `Interlocked*`, `TlsGetValue`, `GetCurrentThreadId`, `GetLastError`, `SetLastError`, `GetTickCount`, `QueryPerformanceCounter` e `RDTSC` (`cntvct_el0`).
- **HLE Nativo ARMv8.2-A (`runtime/skyrim_hle_lifted.c`)**:
  - `BSCRC32` (`0xD6AD70`) substituído pela instrução de hardware **`CRC32B`** (1 ciclo).
  - `NiPoint3::Dot` (`0x472550`) com **FMA ARM64** direto.
  - `memset`, `memcpy` e `memmove` do CRT estático redirecionados para **libc NEON** com 0 spills.
  - `zlib 1.2.3` (descompressão de BSAs e saves) via **`libz` nativa** e matemática SSE/`d3dx9` acelerada em **NEON**.
- **ThinLTO + PGO Real On-Device + ExtTSP**:
  - Compilação direcionada para **ARMv8.2-A** (`-march=armv8.2-a+crc+lse+rcpc+dotprod+fp16 -mtune=cortex-a77`), `-fno-plt`, `-fvisibility=hidden`, `--gc-sections`, `--icf=safe`, `--pack-dyn-relocs=android+relr` e `-Oz` nos módulos frios (`d3dx9`, `bink`, `x3da`).
  - Pipeline completo de **PGO real no dispositivo** (`-PlbPgoGen=ON` → captura em Whiterun 3D com **101.495 funções** e **323,6 bilhões** de execuções em `libmain.so` + `libdxvk_d3d9.so` → build final `-PlbThinLto=ON -PlbPgoUse=...` com layout de blocos **ExtTSP**).

### 2. Pipeline Gráfico, DXVK-Async & Qualcomm SGSR v1 (`v0.21` – `v0.26 APEX`)
- **DXVK-Async (Zero Shader Stutter)**: compilação assíncrona sob demanda de pipelines gráficos nos 3 compiler threads (núcleos Little) e `vkCreateGraphicsPipelines()` totalmente **lock-free** (eliminando contenção no spinlock da thread de render).
- **Persistência Automática do `VkPipelineCache`**: gravação periódica em background (a cada 20s) + flush no `onPause` do Android (`dxvk_save_pipeline_cache`), evitando recompilar shaders do zero ao reabrir o jogo.
- **Metrônomo Pré-Present (Frame Pacing 30/40/60 FPS)**: limitador (`FpsLimiter::delay`) executado **antes** de `vkQueuePresentKHR` com compensação simétrica de desvio, entregando frames em ritmo exato de `33,33 ms` (alinhado 4:1 a telas 120 Hz) enquanto a GPU renderiza em paralelo.
- **Qualcomm SGSR v1 (1-Pass Spatial Upscaler)**: shader SPIR-V nativo integrado ao `DxvkSwapchainBlitter` (`dxvk_present_frag_sgsr.frag`), fazendo upscale edge-directed de `540p`/`720p` → `1080p` em 1 única passagem na GPU com custo ~0 FPS e nitidez muito superior ao bilinear.
- **Hardware Composer (HWC) Upscaling**: redimensionamento de backbuffer via `ANativeWindow_setBuffersGeometry`, delegando a escala ao DPU do display com zero custo de GPU.
- **D3D9 Bridge Otimizada (`runtime/d3d9_bridge.*`)**:
  - `com_host()` inline (era o 6º maior hotspot de CPU do processo).
  - **Cache shadow de constantes float VS (256×vec4) e PS (224×vec4)**, eliminando uploads duplicados e churn de descritores Vulkan.
  - Tabela flat O(1) de 32 slots (`g_fast_shadows`) e `std::unordered_map` no lugar de `std::map` no espelhamento de Vertex/Index Buffers.
- **Precisão FP16 & Correções Visuais**:
  - Shaders DXSO otimizados com FP16 (`relaxed precision`) para maior throughput na Adreno 650.
  - Correção de **glitch gráfico no rosto de NPCs** (FaceGen).
  - Correção de **rastro azul ao atacar com armas** (preservação correta de alpha HDR e precisão de depth/refraction).
  - Correção de **tela preta ao desligar e religar a tela** (sleep/resume do swapchain).
  - VSync `MAILBOX` sem travar a fila de GPU + **Limitador de FPS** nativo (`DXVK_FRAME_RATE`: 24/30/40/45/50/60 ou sem limite).
- **Drivers Vulkan Customizados (`libadrenotools`)**:
  - Importação e troca de drivers **Adreno / Turnip** (`.zip`) direto pelo launcher.
  - Proteção automática contra travamento de clock do driver KGSL em 305 MHz + suporte a **Android Performance Hint API (ADPF)**.

### 3. Runtime, Memória, Despacho & Afinidade 1+3+4 (`v0.21` – `v0.25 APEX`)
- **Despacho Polimórfico**: cache global atualizado para **32K entradas 2-way set-associative** + **inline cache polimórfico de 2 entradas (`CALL_IC2`)** por call-site indireto para chamadas virtuais C++.
- **Alocador Heap Lock-Free por Thread (`runtime/heap.c`)**: slab cache por thread para blocos `<= 512 B` (24 blocos por classe, com proteção anti-double-free via flag `F_CACHED`), removendo contenção no mutex global do heap.
- **Afinidade Anti-Preempção & Scheduling (`runtime/kernel32.c`, `sync_spinlock.h`)**:
  - Main/Render Thread (`nice -8`) e DXVK CS/Submit (`nice -4`) no cluster rápido (`cpu4-7`).
  - Workers de streaming/loading/Havok liberados para `0-7` (evitando contenção em 2 núcleos quando `core_ctl` isola `cpu4`/`cpu7` a 30 FPS).
  - Threads de fundo (compiladores DXVK-Async, watchdog, timers) nos núcleos Little (`cpu0-3`).
  - `Spinlock` reduzido de `200` → `24` iterações no ARM64, `Sleep()`/`SleepEx()` via `clock_nanosleep` preciso e buffers de célula/background loading no `Skyrim.ini`.

### 4. Áudio em Tempo Real & Dublagem xWMA (`v0.19` – `v0.23`)
- **AAudio RT Direto + Mixer 5.1 NEON (`runtime/xaudio2.c`)**: callback de baixa latência direto no AAudio, mixagem 5.1 vetorizada em ARM64 NEON, correção de drops de escrita parcial de 1 ms no SDL2 e filtro DSP de-clicking, eliminando estalos no áudio.
- **Decodificação xWMA (`HAVE_FFMPEG_WMA`)**: integração de FFmpeg estático (`wmav1`/`wmav2`/`wmapro`) para vozes e músicas, resolvendo NPCs mudos e dando suporte completo a mods de **dublagem em PT-BR**.

### 5. VFS, BSA `mmap` & Gerenciador de Mods (`v0.19` – `v0.23`)
- **Leitura Zero-Syscall de BSAs/ESMs**: arquivos `.bsa` e `.esm` mapeados diretamente via `mmap`, eliminando overhead de `pread`/FUSE durante streaming de mundo.
- **Cache Persistente de VFS**: tabela em disco de 68.000+ arquivos/diretórios, cache negativo de diretórios, `fstatat` e `.nomedia` automático em `port/mods` — eliminando travamentos de 25s+ no boot com mods soltos grandes.
- **Gerenciador de Mods VFS (`port/mods`)**:
  - Importação assíncrona de `.zip` ou pastas (sem ANR).
  - Detecção e divisão automática de pacotes **FOMOD / multi-opção** em módulos individuais.
  - Ativar/desativar mods individualmente, reordenar prioridade, detectar conflitos de arquivos e validar masters TES4 (`.esp`/`.esm`), com suporte completo a tradução PT-BR (incluindo Main Menu) e dublagem.

### 6. Compatibilidade & Launcher Console OLED (`v0.1` – `v0.25`)
- **Suporte a Cópias Pessoais / DRM-Free**: aceita qualquer cópia 32-bit desempacotada de *Skyrim* (2011 / Legendary Edition) sem trava SHA-1 exclusiva da Steam (além de `TESV_unpacked.exe`), com `applicationId` próprio (`com.tiagosms.skyrim`) para instalação paralela ao app original.
- **Launcher em 5 Abas (Design Console OLED)**:
  - **Jogar**: card interativo com último save `.ess` detectado, pills de perfil ativo (`SGSR`, `HWC`, `FP16`, driver, FPS) e boot em 1 toque.
  - **Gráficos**: perfis rápidos 1-clique (*Bateria 30*, *Equilibrado 30*, *Qualidade 30*, *60 FPS Experimental*), resolução, presets INI, editor rápido de FOV e densidade de grama, seletor de driver Vulkan, Qualcomm SGSR v1, HWC, FP16, limitador e contador de FPS/ms.
  - **Mods**: instalação, ativação, ordem de carga e auditoria de conflitos.
  - **Controles**: suporte integral a controles físicos (Xbox/HID/portáteis), testador visual de gamepad em tempo real, zona morta, combos com botão `Select` e opção de ocultar overlay touch automaticamente.
  - **Sistema**: gerenciamento de saves e diagnósticos do dispositivo/port.

---

## Desempenho Medido (Snapdragon 865 / Adreno 650)

Testado em **MANGMI Pocket_Max** (Snapdragon 865, Adreno 650, Android 13, 1920×1080 120 Hz OLED) na cena 3D aberta fora de Whiterun com **FPS desbloqueado** (driver do sistema Adreno, `FP16=on`):

| Preset (Whiterun 3D, FPS livre) | v0.24 (Baseline) | v0.25 APEX | Observação |
|---|---:|---:|---|
| `540p Baixo` + HWC | 48,8 FPS (20,5 ms) | **53,1 FPS (18,8 ms)** | Ganho puro de CPU (pré-ThinLTO/PGO) |
| `540p Baixo` + **Qualcomm SGSR v1** | — | **54,0 FPS (18,6 ms)** | Upscale 1080p nítido com custo ~0 FPS |
| `720p Equilibrado` (Adreno vs Turnip) | 45,4 FPS (vs 30,8 Turnip) | **30 FPS cravados c/ folga** | Recomendado (também ótimo com SGSR v1) |
| Uso de CPU da Main Thread (Menu) | ~60% | **~42%** | Medido no APK final ThinLTO + PGO |

> **Recomendação para Snapdragon 865:** use o **driver do sistema Adreno** (+47% mais rápido que Turnip no port) em **720p Equilibrado (30 FPS)** ou **540p/720p + Qualcomm SGSR v1** (*Gráficos → Avançado*).

---

## Arquivos do Jogo Necessários

Todos os arquivos vêm da sua instalação de PC de *The Elder Scrolls V: Skyrim* (2011 / Legendary Edition, **32-bit DirectX 9**):

| Para compilar no PC | Para jogar no Android |
|---|---|
| `TESV.exe` (ou `TESV_unpacked.exe`) | `TESV.exe` (ou `TESV_unpacked.exe`) |
| `d3dx9_42.dll` (32-bit) | `d3dx9_42.dll` (32-bit) |
| `binkw32.dll` | `binkw32.dll` |
| `X3DAudio1_7.dll` (32-bit) | `X3DAudio1_7.dll` (32-bit) |
| | `Data/` |

- **Qual executável usar:** qualquer `TESV.exe` 32-bit (2011 / Legendary Edition) sem DRM/SteamStub (ou Steam desempacotado com Steamless). DLCs (`Dawnguard`, `HearthFires`, `Dragonborn`) e `Update.esm` funcionam normalmente. Recomenda-se omitir `HighResTexturePack01-03.*` para economizar ~4,7 GB e evitar o limite de memória de 32-bit.
- **Incompatíveis:** *Special Edition* e *Anniversary Edition* (`SkyrimSE.exe` da Steam/GOG) são 64-bit DirectX 11 e não funcionam neste port.
- `d3dx9_42.dll` e `X3DAudio1_7.dll` (32-bit) vêm do DirectX June 2010 Redistributable (`C:\Windows\SysWOW64` ou `_CommonRedist\DirectX`).

---

## Compilação

### Requisitos
- **Stage 1 (Lifting — Linux/WSL):** Python 3.10+, `capstone==5.0.9`, `pefile==2024.8.26` (`unicorn==2.0.1.post1` apenas para `tools/difftest.py`).
- **Stage 2 (APK — Linux/macOS/Windows):** JDK 17+, Android SDK Platform 34, Build-Tools 34, CMake 3.22.1, **NDK r29 (`29.0.14206865`)** com Clang 21.

### 1. Gerar o código recompilado (`gen/`)
Coloque os binários na pasta `GAME/` e execute na raiz do repositório:

```sh
LIFT_GAME=skyrim tools/regen_gen.sh GAME
```

### 2. Build padrão (ARM64 Fixed-Reg ABI + SGSR v1)
```sh
cd android
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3
```
*(O APK é gerado em `android/app/build/outputs/apk/debug/app-debug.apk`. Mesmo na variante `debug`, o código nativo é compilado em `CMAKE_BUILD_TYPE=Release`.)*

### 3. Build APEX Completo (ThinLTO + PGO On-Device + ExtTSP)
```sh
# 1) Build instrumentado para coletar perfil real no aparelho
cd android
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3 -PlbPgoGen=ON
adb install -r app/build/outputs/apk/debug/app-debug.apk

# 2) Jogue ~60s em mundo aberto (o watchdog grava cache/sky_*.profraw automaticamente),
#    extraia e mescle o perfil:
llvm-profdata merge -output=../pgo/skyrim.profdata sky_*.profraw

# 3) Build final com ThinLTO + PGO + ExtTSP
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3 \
  -PlbThinLto=ON -PlbPgoUse=../pgo/skyrim.profdata
```

### Build Desktop (Linux x86-64, para debug)
`desktop/build.sh` gera `build/lb` (requer `clang`, `cmake`, `ninja`, SDL2 e Vulkan dev). Execute com `build/lb GAME_DIR SAVE_DIR`.

---

## Instalação no Android

Requisitos: Android 9+ (ARM64) com Vulkan 1.1, 3 GB+ de RAM e ~7 GB livres.

1. Instale o APK (`adb install -r app-debug.apk` ou pelo gerenciador de arquivos).
2. Copie os arquivos do jogo (`TESV.exe`, DLLs e pasta `Data/`) para uma pasta fora de `Android/data` (ex.: `Armazenamento Interno/Skyrim/`).
3. Abra o app, selecione a pasta do Skyrim e conceda permissão de armazenamento.
4. Escolha seu perfil na aba **Gráficos** (dica: teste **Qualcomm SGSR v1** em *Avançado*) e clique em **Jogar**.

Saves, logs (`log.txt`), mods (`port/mods`) e INIs ficam em `<pasta-do-jogo>/port/`, preservados mesmo ao desinstalar o app.

Switches opcionais (crie um arquivo vazio em `port/save/`):
| Arquivo | Efeito |
|---|---|
| `singlecore.txt` | Executa todas as threads guest em 1 núcleo (útil para isolar bugs de concorrência). |
| `allcores.txt` | Desativa a afinidade 1+3+4 e libera todos os núcleos. |
| `noprof.txt` | Desativa o profiler de amostragem no `log.txt`. |

---

## Aviso Legal e Licenças

*The Elder Scrolls*, *Skyrim*, *Bethesda* e todos os nomes e assets relacionados pertencem aos seus respectivos proprietários. Este projeto não é afiliado nem endossado pela Bethesda. Não redistribua arquivos gerados a partir do executável ou dados do jogo.

- Projeto base e licença: [ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android) · [LICENSE.md](LICENSE.md)
- Componentes de terceiros mantêm suas licenças originais: **SDL2** (zlib), **dxvk-native** (zlib), **libadrenotools** (BSD-3), **FFmpeg** (LGPL/GPL conforme build) e **Qualcomm SGSR v1** (BSD-3).
