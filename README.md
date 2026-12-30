<div align="center">

**Language / Idioma:** **English** · [Português (Brasil)](README.pt-BR.md)

# The Elder Scrolls V: Skyrim (2011) for Android — Snapdragon 865 Fork

[![Version](https://img.shields.io/badge/Version-0.30-c9a45c?style=for-the-badge)](https://github.com/TiagosMs/Skyrim_Android)
[![Platform](https://img.shields.io/badge/Android%209%2B-ARM64-2e7d32?style=for-the-badge)]()
[![Target](https://img.shields.io/badge/Optimized%20for-Snapdragon%20865%20%2F%20Adreno%20650-1565c0?style=for-the-badge)]()
[![Features](https://img.shields.io/badge/SGSR%20v1%20%7C%20Lock--On%20%7C%20In--Game%20Menu%20%7C%20Mods-6a1b9a?style=for-the-badge)]()

**Run *Skyrim* (2011 / Legendary Edition) natively on Android smartphones and handhelds — without a Windows emulator — heavily optimized for Snapdragon 865 / Adreno 650.**

[Features](#-highlights-v030) · [Controls](#-in-game-controls--shortcuts) · [Mods](#-mod-compatibility) · [How to Get the APK](#-how-to-get-the-apk) · [Install & Play](#-how-to-install-and-play-on-android) · [FAQ](#-frequently-asked-questions-faq) · [Docs](#-documentation)

</div>

---

## Credits to the Original Creator

This project is an independent fork of **[ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android)**, created by **[@ttom795](https://github.com/ttom795)**.

All credit for the foundational architecture — statically recompiling the 32-bit PC executable into native ARM64 code, the Win32/D3D9 runtime, `dxvk-native` integration, and the original Android port — belongs to the original author.

- Original repository: [github.com/ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android)
- Original community Discord: [discord.gg/df3cK2JCqs](http://discord.gg/df3cK2JCqs)
- Original release history: [RELEASES.md](RELEASES.md)

> **Important:** This repository contains **source code only** — no game executables, DLLs, or assets are included. You must provide your own PC copy of *The Elder Scrolls V: Skyrim* (2011 / Legendary Edition, 32-bit).

---

## Highlights (`v0.30`)

Built to deliver a smooth, console-like experience on ARM64 Android devices, specifically tuned for **Snapdragon 865 / Adreno 650**:

- **Smooth, stutter-free performance:** locks **30 FPS at 720p** with huge CPU headroom (and up to **45–55+ FPS** in *60 FPS Turbo* mode), with background shader compilation and consistent frame pacing.
- **Crisper visuals with Qualcomm SGSR v1:** upscales lower internal resolutions (e.g., 540p or 720p) to 1080p in a single GPU pass with noticeably sharper edges and virtually zero FPS loss.
- **Native Target Lock-On (`v0.30`):** Dark Souls-style enemy lock-on built natively into the port (`R3` to lock/unlock, Right Stick left/right to switch enemies, 3D reticle overlay) — works out of the box with zero external script extenders.
- **In-Game Quick Menu (`v0.29`):** adjust FPS cap, Qualcomm SGSR v1, FPS counter, audio mute, touch/gamepad options, and Lock-On **without leaving the game**, plus a **Save & Exit to Launcher** button that triggers Quicksave, flushes the Vulkan cache, and returns cleanly to the launcher.
- **5-Tab Console-Style Launcher:**
  - **Play:** displays your latest save thumbnail and launches in one tap.
  - **Graphics:** 1-click presets (*Battery 30*, *Balanced 30*, *Quality 30 SGSR*, *60 FPS Turbo*), resolution, FOV, grass density, FPS limiter, and custom **Adreno / Turnip** Vulkan driver loader.
  - **Mods:** isolated virtual mod manager (`port/mods/`) to import, toggle, reorder, and check file conflicts — with full localization (including Main Menu) and native xWMA voice/audio decoding.
  - **Controls:** full physical controller support, real-time gamepad tester, deadzone, Nintendo layout swap, and optional auto-hiding touch controls.
  - **Saves & System:** `.zip` save backup/restore and device diagnostics.
- **Broad PC Copy Support:** works with unpacked/DRM-free 32-bit copies of *Skyrim* (2011 / Legendary Edition) as well as unpacked Steam copies.

---

## In-Game Controls & Shortcuts

| Input | Action |
|---|---|
| **`Select + Start`** *(or Android **Back** / top **`MENU`** pill)* | Open / close the **In-Game Quick Menu** |
| **`R3`** *(Right Stick click)* | **Lock-On / Unlock** nearest enemy *(switches 1st/3rd person normally when no target is in view)* |
| **Right Stick** *(flick Left / Right)* | Switch to next enemy left or right while locked on |
| **`Select + LB`** | Quicksave (`F5`) |
| **`Select + RB`** | Quickload (`F9`) |
| **`Select + Y`** | Cycle FPS overlay (`Off` → `FPS` → `FPS + ms`) |
| **`Select + X`** | Toggle Developer Console (`~`) + on-screen keyboard |

---

## Mod Compatibility

Because this port executes the game natively on ARM64 rather than emulating Windows:

- **What works:**
  - Standard plugins (`.esp`, `.esm`) and archives (`.bsa`)
  - Texture, mesh, lighting, weather, and audio/voiceover replacers
  - Pure animation replacers (`.hkx` files replacing vanilla animations)
  - UI/interface files (`.swf`) and language translations
  - Pure Papyrus script mods (that do not rely on external script-extender functions)
- **What does NOT work:**
  - **SKSE** (Skyrim Script Extender) and any mod that depends on **x86 `.dll` plugins** or SKSE-only script functions
  - Mods made for **Special Edition (SE)** or **Anniversary Edition (AE)** — always use mods built for **Classic Skyrim (2011 / Legendary Edition, 32-bit)**

All mods imported through the launcher live isolated inside `<your-game-folder>/port/mods/` and can be enabled, disabled, or reordered without modifying your base `Data/` folder.

---

## How to Get the APK

### Why is there no ready-to-download APK here?
This port uses **static recompilation**: the native library inside the APK (`libmain.so`) is generated directly from your own `TESV.exe` and PC DLLs. Sharing a pre-built APK publicly would redistribute code derived from the original commercial game files.

Because of that, **you build your own APK on a PC** (Linux, macOS, or Windows via WSL2) in a few minutes using your legitimate PC copy of the game.

### Step 1 — Gather the 4 required 32-bit PC files
From your PC installation of *The Elder Scrolls V: Skyrim* (2011 / Legendary Edition, 32-bit):
1. `TESV.exe` *(unpacked / DRM-free; Steam copies must be unpacked first with Steamless)*
2. `d3dx9_42.dll` *(32-bit — from DirectX June 2010 Redist / `C:\Windows\SysWOW64`)*
3. `binkw32.dll`
4. `X3DAudio1_7.dll` *(32-bit — from DirectX June 2010 Redist / `C:\Windows\SysWOW64`)*

> *Note:* **Special Edition / Anniversary Edition (`SkyrimSE.exe`)** is 64-bit DirectX 11 and will **not** work.

### Step 2 — Install the free build tools on your PC
- **Python 3.10+** with `capstone==5.0.9` and `pefile==2024.8.26`:
  ```sh
  pip install capstone==5.0.9 pefile==2024.8.26
  ```
- **JDK 17+** (e.g., Eclipse Temurin / OpenJDK 17)
- **Android SDK** (via Android Studio or `sdkmanager`) with:
  - Android SDK Platform **34**
  - Build-Tools **34**
  - CMake **3.22.1**
  - NDK **r29 (`29.0.14206865`)**

*(On Windows, run Step 3 inside **WSL2 / Ubuntu**, then run Step 4 in WSL2 or Windows PowerShell.)*

### Step 3 — Clone the repo and generate the translated code (`gen/`)
```sh
git clone https://github.com/TiagosMs/Skyrim_Android.git
cd Skyrim_Android
mkdir -p GAME
# Copy TESV.exe, d3dx9_42.dll, binkw32.dll, and X3DAudio1_7.dll into GAME/
LIFT_GAME=skyrim tools/regen_gen.sh GAME
```

### Step 4 — Build the APK
```sh
cd android
./gradlew assembleDebug -PndkVersion=29.0.14206865 -PlbGenJobs=3
```
*(Even though the Gradle task is named `assembleDebug`, the native C/C++ game code is always compiled in full `Release` optimization mode.)*

When it finishes, your ready-to-install APK will be located at:
```
android/app/build/outputs/apk/debug/app-debug.apk
```
Copy `app-debug.apk` to your Android device (or install via `adb install -r app-debug.apk`).

> Want maximum performance with **ThinLTO + on-device PGO**? See [docs/TECHNICAL_OPTIMIZATIONS.md](docs/TECHNICAL_OPTIMIZATIONS.md).

---

## How to Install and Play on Android

**Device requirements:** Android 9+ (64-bit / ARM64), Vulkan 1.1 support, 3 GB+ RAM, ~7 GB free storage.

1. **Install the APK** you built in the section above.
2. **Copy your PC game files** (`TESV.exe`, `d3dx9_42.dll`, `binkw32.dll`, `X3DAudio1_7.dll`, and the entire `Data/` folder) to a folder in internal storage outside `Android/data` (for example: `Internal Storage/Skyrim/`).
   - Official DLCs (`Dawnguard`, `HearthFires`, `Dragonborn`) work normally. Disabling `HighResTexturePack01-03.esp` is recommended to save ~4.7 GB and reduce 32-bit memory pressure.
3. **Open the app**, tap **Select game folder**, choose your Skyrim folder, and grant storage permission.
4. **Recommended settings for Snapdragon 865 / Adreno 650:**
   - Keep the **System Adreno Vulkan driver** (tested ~47% faster than Turnip in this port).
   - Choose **Balanced 30** (720p) or **Quality 30 SGSR** (or **540p + Qualcomm SGSR v1** for higher frame rates).
5. Tap **Play**!

*All saves, mods (`port/mods/`), logs, and INI files are stored inside `<your-game-folder>/port/`, so they remain safe across app updates.*

---

## Frequently Asked Questions (FAQ)

<details>
<summary><b>Do I need Winlator, Wine, or a Windows emulator?</b></summary>

**No.** This is a standalone native Android app. There is no Windows layer, no Wine, and no real-time x86 CPU emulation overhead, resulting in much better battery life, lower heat, and smoother frame pacing.
</details>

<details>
<summary><b>Can I use my PC save files?</b></summary>

**Yes.** Copy your `.ess` save files into `<your-game-folder>/port/save/Documents/My Games/Skyrim/Saves/` (or restore a `.zip` backup from the **Saves & System** tab).
</details>

<details>
<summary><b>Does it work on devices other than Snapdragon 865?</b></summary>

**Yes.** Any ARM64 Android 9+ device with Vulkan 1.1 can run it. The optimizations (Adreno TBDR render passes, FP16 shaders, Qualcomm SGSR v1, core scheduling, and PGO tuning) are specifically calibrated for **Snapdragon 865 / Adreno 650**, and also benefit newer Snapdragon/Adreno chips and other ARM64 SoCs.
</details>

<details>
<summary><b>Should I use the system Adreno driver or Turnip on Snapdragon 865?</b></summary>

On Snapdragon 865 / Adreno 650, the **system Adreno driver** tested ~47% faster than Turnip with full TBDR and FP16 optimizations enabled. You can still import and switch custom Turnip `.zip` drivers anytime in the **Graphics** tab.
</details>

---

## Documentation

- **[How It Works Under the Hood (Non-Technical Guide)](docs/HOW_IT_WORKS.md)** · *([Versão em Português](docs/COMO_FUNCIONA.md))*
- **[Technical Optimizations (`v0.1` → `v0.30`), Benchmarks & Advanced PGO Build](docs/TECHNICAL_OPTIMIZATIONS.md)** · *([Versão em Português](docs/OTIMIZACOES_TECNICAS.md))*

---

## Legal Notice & Licenses

*The Elder Scrolls*, *Skyrim*, *Bethesda*, and all related names and assets belong to their respective owners. This project is neither affiliated with nor endorsed by Bethesda. Do not redistribute binaries or files generated from the game executable or assets.

- Base project & license: [ttom795/Skyrim_Android](https://github.com/ttom795/Skyrim_Android) · [LICENSE.md](LICENSE.md)
- Third-party components retain their respective licenses: **SDL2** (zlib), **dxvk-native** (zlib), **libadrenotools** (BSD-3), **FFmpeg** (LGPL/GPL depending on build), and **Qualcomm SGSR v1** (BSD-3).
