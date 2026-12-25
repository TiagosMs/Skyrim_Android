/* Build metadata and resolved hook addresses for Skyrim (2011, 32-bit x86).
 * tools/regen_gen.sh generates gen/skyrim_build.h from the target TESV.exe;
 * when absent, fall back to the standard 1.9.32.0.8 layout. */
#pragma once

#if defined(__has_include)
#if __has_include("skyrim_build.h")
#include "skyrim_build.h"
#endif
#endif

#ifndef SKYRIM_BUILD_PE_TIMESTAMP
#define SKYRIM_BUILD_PE_TIMESTAMP  0x51437CE5u
#endif
#ifndef SKYRIM_BUILD_PE_ENTRY
#define SKYRIM_BUILD_PE_ENTRY      0x00F568A1u
#endif
#ifndef SKYRIM_BUILD_PE_IMAGESIZE
#define SKYRIM_BUILD_PE_IMAGESIZE  0x01988000u
#endif
#ifndef SKYRIM_ADDR_GAMEPAD_ENABLE
#define SKYRIM_ADDR_GAMEPAD_ENABLE 0x012C3650u
#endif
#ifndef SKYRIM_ADDR_IMENU_RENDER
#define SKYRIM_ADDR_IMENU_RENDER   0x00847000u
#endif
#ifndef SKYRIM_ADDR_VT_HUD
#define SKYRIM_ADDR_VT_HUD         0x010E537Cu
#endif
#ifndef SKYRIM_ADDR_VT_FAVORITES
#define SKYRIM_ADDR_VT_FAVORITES   0x010E4E18u
#endif
