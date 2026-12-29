# The game: host runtime + recompiled code from port/runtime and port/gen.
get_filename_component(PORT ${CMAKE_CURRENT_SOURCE_DIR}/../../../.. ABSOLUTE)
file(GLOB GEN_SRC ${PORT}/gen/*.c)
file(GLOB RT_SRC CONFIGURE_DEPENDS ${PORT}/runtime/*.c)
file(GLOB RT_CXX CONFIGURE_DEPENDS ${PORT}/runtime/*.cpp)
list(REMOVE_ITEM RT_SRC ${PORT}/runtime/skyrim_hle_lifted.c)

option(LB_STRICT_ORDER "x86 (TSO) ordering for guest memory accesses" OFF)
option(LB_REG_ABI "ARM64 fixed-register preserve_none lifted guest ABI" ON)
option(LB_THINLTO "Enable ThinLTO cross-TU inlining across lifted code & runtime" OFF)
option(LB_PGO_GEN "Build with PGO instrumentation (-fprofile-generate)" OFF)
set(LB_PGO_USE "" CACHE FILEPATH "Path to merged .profdata file for PGO (-fprofile-use)")

add_library(lbgen OBJECT ${GEN_SRC} ${PORT}/runtime/skyrim_hle_lifted.c)
set_property(TARGET lbgen PROPERTY JOB_POOL_COMPILE gen)
target_include_directories(lbgen PRIVATE ${PORT}/runtime ${PORT}/gen)
target_compile_definitions(lbgen PRIVATE GAME_SKYRIM)
if(LB_STRICT_ORDER)
  target_compile_definitions(lbgen PRIVATE LB_STRICT_ORDER)
endif()

# Tuned for Snapdragon 865 (Kryo 585 / Cortex-A77, ARMv8.2-A w/ CRC32, LSE, RCPC, dotprod, FP16).
# -fvisibility=hidden -fno-plt eliminates GOT/PLT indirection across 90k+ lifted functions.
# -ffunction-sections -fdata-sections enables LLD --gc-sections and --icf=safe code folding.
target_compile_options(lbgen PRIVATE -std=gnu11 -O2
    -march=armv8.2-a+crc+lse+rcpc+dotprod+fp16 -mtune=cortex-a77
    -g0 -fno-strict-aliasing -fwrapv -fsigned-char -w -fPIC -fvisibility=hidden -fno-plt
    -ffunction-sections -fdata-sections)

if(LB_REG_ABI AND ANDROID_ABI STREQUAL "arm64-v8a")
  target_compile_definitions(lbgen PRIVATE LB_REG_ABI)
  target_compile_options(lbgen PRIVATE
      -ffixed-x20 -ffixed-x21 -ffixed-x22 -ffixed-x23 -ffixed-x24
      -ffixed-x25 -ffixed-x26 -ffixed-x27 -ffixed-x28)
endif()

# Compile cold lifted DLL modules (d3dx9 texture loader, bink video, X3DAudio) with -Oz
# to slash libmain.so footprint and keep L1i/L2 cache hot for TESV.exe gameplay code.
file(GLOB COLD_LIFT_SRC ${PORT}/gen/d3dx9_*.c ${PORT}/gen/bink_*.c ${PORT}/gen/x3da_*.c)
set_source_files_properties(${COLD_LIFT_SRC} PROPERTIES COMPILE_OPTIONS "-Oz")

set(MAIN_ASM "")
if(LB_REG_ABI AND ANDROID_ABI STREQUAL "arm64-v8a")
  set(MAIN_ASM ${PORT}/runtime/reg_abi_arm64.S)
endif()

add_library(main SHARED ${RT_SRC} ${RT_CXX} ${MAIN_ASM} $<TARGET_OBJECTS:lbgen>)
target_include_directories(main PRIVATE ${PORT}/runtime ${PORT}/gen ../sdlinc
    ../dxvk/include/native/directx ../dxvk/include/native/windows ../dxvk/include/native)
target_compile_definitions(main PRIVATE DXVK_NATIVE GAME_SKYRIM)
if(LB_REG_ABI AND ANDROID_ABI STREQUAL "arm64-v8a")
  target_compile_definitions(main PRIVATE LB_REG_ABI)
endif()
target_compile_options(main PRIVATE -O3
    -march=armv8.2-a+crc+lse+rcpc+dotprod+fp16 -mtune=cortex-a77
    -fno-strict-aliasing -fwrapv -fsigned-char -Wno-everything -fno-plt
    -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)
target_link_options(main PRIVATE -Wl,--gc-sections -Wl,--icf=safe -Wl,--pack-dyn-relocs=android+relr)

if(LB_PGO_GEN)
  target_compile_definitions(main PRIVATE LB_PGO_GEN)
  target_compile_options(lbgen PRIVATE -fprofile-generate)
  target_compile_options(main PRIVATE -fprofile-generate)
  target_link_options(main PRIVATE -fprofile-generate)
elseif(LB_PGO_USE AND EXISTS "${LB_PGO_USE}")
  target_compile_options(lbgen PRIVATE -fprofile-use=${LB_PGO_USE} -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -mllvm -enable-ext-tsp-block-placement=true)
  target_compile_options(main PRIVATE -fprofile-use=${LB_PGO_USE} -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -mllvm -enable-ext-tsp-block-placement=true)
  get_filename_component(LB_PGO_DIR "${LB_PGO_USE}" DIRECTORY)
  if(EXISTS "${LB_PGO_DIR}/main_order.txt")
    target_link_options(main PRIVATE "-Wl,--symbol-ordering-file=${LB_PGO_DIR}/main_order.txt" -Wl,--no-warn-symbol-ordering)
  endif()
endif()

if(LB_THINLTO)
  target_compile_options(lbgen PRIVATE -flto=thin)
  target_compile_options(main PRIVATE -flto=thin)
  target_link_options(main PRIVATE -flto=thin -Wl,--lto-O2 -Wl,--thinlto-jobs=3 -Wl,-mllvm,-enable-ext-tsp-block-placement=true)
endif()

target_link_libraries(main PRIVATE SDL2 dxvk_d3d9 m z $<$<BOOL:${ANDROID}>:adrenotools> $<$<BOOL:${ANDROID}>:dl> $<$<BOOL:${ANDROID}>:log> $<$<BOOL:${ANDROID}>:android>)

# Minimal static FFmpeg (wmav1/wmav2/wmapro) for Skyrim xWMA voice & music decoding.
set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../ffmpeg")
set(FFMPEG_LIB_DIR "${FFMPEG_ROOT}/lib/${ANDROID_ABI}")
if(EXISTS "${FFMPEG_LIB_DIR}/libavcodec.a" AND EXISTS "${FFMPEG_LIB_DIR}/libavutil.a")
  target_compile_definitions(main PRIVATE HAVE_FFMPEG_WMA)
  target_include_directories(main PRIVATE "${FFMPEG_ROOT}/include")
  target_link_libraries(main PRIVATE "${FFMPEG_LIB_DIR}/libavcodec.a" "${FFMPEG_LIB_DIR}/libavutil.a")
  target_link_options(main PRIVATE -Wl,-Bsymbolic -Wl,--exclude-libs,libavcodec.a -Wl,--exclude-libs,libavutil.a)
endif()
