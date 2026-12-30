# How the Port Works Under the Hood (Non-Technical Guide)

**Language / Idioma:** **English** · [Português (Brasil)](COMO_FUNCIONA.md)

This guide explains in plain language **how PC Skyrim runs natively on Android**, why it is lighter than Windows emulators, and what our optimizations for **Snapdragon 865 / Adreno 650** do in practice.

---

## 1. What is a Game "Engine"?

Think of a game as a **complete restaurant**:
- The **game data (`Data/`, maps, textures, music, dialogues, quests)** are the **ingredients and menu**.
- The **Engine (`TESV.exe` — Bethesda's Creation Engine)** is the **entire kitchen**: stoves, cooks, timing, and rules preparing every dish in real time.

Inside Skyrim's `TESV.exe` there are **90,390 functions** handling everything at once:
- **Physics & Animations (Havok):** gravity, weapon collisions, ragdolls, dragons, horses.
- **AI:** NPC schedules, combat decisions, reactions.
- **Scripting (Papyrus):** quests, spells, dialogues, and scripted events.
- **UI, Audio, Faces (FaceGen), Lighting, and Save Files (`.ess`).**

---

## 2. How Does `Skyrim_Android` Run Without Windows?

Skyrim (2011) was built for **PC (Windows + x86 CPU + DirectX 9)**. Android speaks a different language: **ARM64 CPU + Vulkan graphics**.

Instead of emulating an entire Windows PC on the fly (which burns CPU and battery), this port uses **static recompilation**:

1. **At build time (once on PC):** the recompiler reads the 90,390 functions from `TESV.exe` and translates them directly into native **ARM64** machine code.
2. **While playing (on Android):**
   - The **Snapdragon CPU** executes that translated code directly — no CPU emulator needed.
   - Whenever the game asks Windows to open a file, play audio, or read a controller, our **native Android runtime** answers directly.
   - Whenever the game draws **DirectX 9** graphics, **DXVK** translates those calls into **Vulkan** for the **Adreno GPU**.

```mermaid
flowchart LR
    A["Original Skyrim (90,390 functions translated to ARM64)"] --> B["Native Android Runtime (Audio, Controls, Mods, Lock-On)"]
    A --> C["D3D9 Graphics Bridge"]
    C --> D["DXVK + SGSR v1 (DirectX 9 -> Vulkan)"]
    D --> E["Adreno GPU (Draws on screen)"]
```

---

## 3. Why Optimize Surgically Instead of Rewriting the Whole Engine?

Rewriting 90,390 functions by hand takes over a decade and easily breaks quests, physics, PC saves, and mods. Instead, this fork uses a **surgical hybrid approach**:
- Keep **~95% of Skyrim's original logic intact** (preserving full quest, save, physics, and mod compatibility).
- Rewrite and tune in native ARM64 only the **~5% critical hotspots** that drive CPU, memory, and GPU load:
  1. **Mobile TBDR GPU tuning (Adreno 650):** prevents unnecessary RAM reads/writes of temporary shadow and depth tiles every frame.
  2. **Native ARM64 replacements (HLE):** functions called billions of times (string handling, hashing, file lookups, audio mixing, synchronization locks) run as hand-tuned ARM64/NEON code.
  3. **On-device Profile-Guided Optimization (PGO):** the compiler measures real gameplay on Snapdragon 865 and packs hot code side-by-side in memory for fast CPU cache hits.
  4. **Anti-Stutter + Frame Metronome + Qualcomm SGSR v1:** compiles shaders asynchronously on background cores, paces frames cleanly (33.3 ms at 30 FPS), and sharpens upscaled resolutions with virtually zero cost.
  5. **Built-in native features:** In-Game Quick Menu (`v0.29`) and Dark Souls-style Target Lock-On (`v0.30`) running natively inside the runtime without needing external script extenders.

---

← [Back to Main Page](../README.md) · [Technical Optimizations & Benchmarks](TECHNICAL_OPTIMIZATIONS.md)
