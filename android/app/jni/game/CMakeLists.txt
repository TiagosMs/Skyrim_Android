# The game: host runtime + recompiled code from port/runtime and port/gen.
get_filename_component(PORT ${CMAKE_CURRENT_SOURCE_DIR}/../../../.. ABSOLUTE)
file(GLOB GEN_SRC ${PORT}/gen/*.c)
file(GLOB RT_SRC ${PORT}/runtime/*.c)
file(GLOB RT_CXX ${PORT}/runtime/*.cpp)

add_library(lbgen OBJECT ${GEN_SRC})
set_property(TARGET lbgen PROPERTY JOB_POOL_COMPILE gen)
target_include_directories(lbgen PRIVATE ${PORT}/runtime ${PORT}/gen)
target_compile_definitions(lbgen PRIVATE GAME_SKYRIM)
# -DLB_STRICT_ORDER=ON: full x86 memory ordering in the recompiled code (as 0.17-0.20; slower)
option(LB_STRICT_ORDER "x86 (TSO) ordering for guest memory accesses" OFF)
if(LB_STRICT_ORDER)
  target_compile_definitions(lbgen PRIVATE LB_STRICT_ORDER)
endif()
# Tuned for Snapdragon 865 (Kryo 585 / Cortex-A77, ARMv8.2-A w/ LSE, RCPC, dotprod, FP16).
# -fvisibility=hidden -fno-plt eliminates GOT/PLT indirection across 96k lifted functions.
target_compile_options(lbgen PRIVATE -std=gnu11 -O2
    -march=armv8.2-a+lse+rcpc+dotprod+fp16 -mtune=cortex-a77
    -g0 -fno-strict-aliasing -fwrapv -fsigned-char -w -fPIC -fvisibility=hidden -fno-plt)
# The lifted D3DCompiler runs every runtime shader compile (on the phone's GPU
# path): build it with full optimisation. Everything is -O2 now (speed).
file(GLOB D3DC_SRC ${PORT}/gen/x3da_*.c)
set_source_files_properties(${D3DC_SRC} PROPERTIES COMPILE_OPTIONS "-O2")

add_library(main SHARED ${RT_SRC} ${RT_CXX} $<TARGET_OBJECTS:lbgen>)
target_include_directories(main PRIVATE ${PORT}/runtime ${PORT}/gen ../sdlinc
    ../dxvk/include/native/directx ../dxvk/include/native/windows ../dxvk/include/native)
target_compile_definitions(main PRIVATE DXVK_NATIVE GAME_SKYRIM)
target_compile_options(main PRIVATE -O3
    -march=armv8.2-a+lse+rcpc+dotprod+fp16 -mtune=cortex-a77
    -fno-strict-aliasing -fwrapv -fsigned-char -Wno-everything -fno-plt
    $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)
target_link_libraries(main PRIVATE SDL2 dxvk_d3d9 m $<$<BOOL:${ANDROID}>:adrenotools> $<$<BOOL:${ANDROID}>:dl> $<$<BOOL:${ANDROID}>:log> $<$<BOOL:${ANDROID}>:android>)

# Minimal static FFmpeg (wmav1/wmav2/wmapro) for Skyrim xWMA voice & music decoding.
set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../ffmpeg")
set(FFMPEG_LIB_DIR "${FFMPEG_ROOT}/lib/${ANDROID_ABI}")
if(EXISTS "${FFMPEG_LIB_DIR}/libavcodec.a" AND EXISTS "${FFMPEG_LIB_DIR}/libavutil.a")
  target_compile_definitions(main PRIVATE HAVE_FFMPEG_WMA)
  target_include_directories(main PRIVATE "${FFMPEG_ROOT}/include")
  target_link_libraries(main PRIVATE "${FFMPEG_LIB_DIR}/libavcodec.a" "${FFMPEG_LIB_DIR}/libavutil.a")
  target_link_options(main PRIVATE -Wl,-Bsymbolic -Wl,--exclude-libs,libavcodec.a -Wl,--exclude-libs,libavutil.a)
endif()
