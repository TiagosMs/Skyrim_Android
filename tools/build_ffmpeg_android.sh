#!/bin/sh
# Builds minimal static libavcodec + libavutil (wmav1/wmav2/wmapro decoders only)
# for Android arm64-v8a so Skyrim xWMA (0x0161/0x0162) voices and music decode natively.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
NDK="${ANDROID_NDK_HOME:-${ANDROID_HOME:-$HOME/.android/sdk}/ndk/29.0.14206865}"
TOOLCHAIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64"
CC="$TOOLCHAIN/bin/aarch64-linux-android28-clang"
AR="$TOOLCHAIN/bin/llvm-ar"
NM="$TOOLCHAIN/bin/llvm-nm"
RANLIB="$TOOLCHAIN/bin/llvm-ranlib"
STRIP="$TOOLCHAIN/bin/llvm-strip"

FFVER="6.1.2"
WORK="/tmp/ffmpeg_skyrim_wma"
OUT="$ROOT/android/app/jni/ffmpeg"

mkdir -p "$WORK" "$OUT"
if [ ! -f "$WORK/ffmpeg-$FFVER.tar.xz" ]; then
    curl -fsSL "https://ffmpeg.org/releases/ffmpeg-$FFVER.tar.xz" -o "$WORK/ffmpeg-$FFVER.tar.xz"
fi
rm -rf "$WORK/src" "$WORK/build"
mkdir -p "$WORK/src" "$WORK/build"
tar -xf "$WORK/ffmpeg-$FFVER.tar.xz" -C "$WORK/src" --strip-components=1

cd "$WORK/build"
"$WORK/src/configure" \
    --prefix="$OUT" \
    --libdir="$OUT/lib/arm64-v8a" \
    --target-os=android \
    --arch=aarch64 \
    --enable-cross-compile \
    --cc="$CC" \
    --as="$CC" \
    --ar="$AR" \
    --nm="$NM" \
    --ranlib="$RANLIB" \
    --strip="$STRIP" \
    --enable-pic \
    --enable-static \
    --disable-shared \
    --disable-everything \
    --disable-programs \
    --disable-doc \
    --disable-debug \
    --disable-network \
    --disable-avdevice \
    --disable-avformat \
    --disable-swscale \
    --disable-avfilter \
    --disable-swresample \
    --disable-postproc \
    --disable-autodetect \
    --disable-iconv \
    --enable-asm \
    --enable-neon \
    --enable-decoder=wmav1,wmav2,wmapro \
    --extra-cflags="-O3 -march=armv8.2-a -mtune=cortex-a77 -fPIC -fvisibility=hidden"

make -j"$(nproc)"
make install-libs install-headers
rm -rf "$OUT/lib/arm64-v8a/pkgconfig"
ls -lh "$OUT/lib/arm64-v8a/"
echo "FFmpeg minimal WMA arm64-v8a installed to $OUT"
