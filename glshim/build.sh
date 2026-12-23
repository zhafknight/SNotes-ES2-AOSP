#!/bin/sh
# Build the S Pen GLES3-on-GLES2 shim (libsnshim.so, libSNE.so) for armeabi-v7a.
#
# Uses the Android NDK (r26 or newer) from ANDROID_NDK_HOME, or any clang plus
# NDK-layout sysroot given as SNOTES_CLANG, SNOTES_SYSROOT, SNOTES_BUILTINS.
#   ./build.sh          the two libraries patch 030 ships
#   ./build.sh tests    also sntest/snvary, on-device shader translation checks
set -e
API=29
D=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-$D/out}

if [ -z "$SNOTES_CLANG" ]; then
    [ -n "$ANDROID_NDK_HOME" ] || { echo "glshim: set ANDROID_NDK_HOME (run ./setup.sh)" >&2; exit 1; }
    TC=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*-x86_64)
    SNOTES_CLANG=$TC/bin/clang
    SNOTES_SYSROOT=$TC/sysroot
    SNOTES_BUILTINS=$(ls "$TC"/lib/clang/*/lib/linux/libclang_rt.builtins-arm-android.a 2>/dev/null | tail -1)
fi
CC=$SNOTES_CLANG
SYSROOT=$SNOTES_SYSROOT
LIBDIR=$SYSROOT/usr/lib/arm-linux-androideabi/$API
for f in "$CC" "$LIBDIR/crtbegin_so.o" "$SNOTES_BUILTINS"; do
    [ -e "$f" ] || { echo "glshim: missing $f" >&2; exit 1; }
done

mkdir -p "$OUT"
CFLAGS="--target=armv7a-linux-androideabi$API --sysroot=$SYSROOT -isystem $SYSROOT/usr/include/arm-linux-androideabi -mthumb -O2 -fPIC -Wall -Wextra -Wno-unused-parameter -fvisibility=hidden -std=gnu11"
LIBS="-ldl -llog -lc -lm $SNOTES_BUILTINS"

build_so() {
    name=$1; shift
    "$CC" $CFLAGS -shared -Wl,-soname,$name -nostdlib -L"$LIBDIR" "$LIBDIR/crtbegin_so.o" \
        -Wl,--no-undefined -Wl,-z,max-page-size=16384 -fuse-ld=lld \
        "$@" $LIBS "$LIBDIR/crtend_so.o" -o "$OUT/$name"
}
build_exe() {
    name=$1; shift
    "$CC" $CFLAGS -fPIE -pie -nostdlib -L"$LIBDIR" "$LIBDIR/crtbegin_dynamic.o" -fuse-ld=lld \
        "$@" -lEGL -lGLESv2 $LIBS "$LIBDIR/crtend_android.o" -o "$OUT/$name"
}

build_so libsnshim.so "$D/gl.c" "$D/xlate.c"
build_so libSNE.so "$D/egl.c"
if [ "$1" = tests ]; then
    build_exe sntest "$D/sntest.c" "$D/xlate.c"
    build_exe snvary "$D/snvary.c" "$D/xlate.c"
fi
echo "glshim: built in $OUT"
