#!/bin/sh
# Cross-builds pygame 2.6.1's surface module for armhf with NEON.
#
#   SYSROOT=/path/to/armhf-root sh build.sh [outdir]
#
# SYSROOT is an armhf root with python3.13 headers (libpython3.13-dev) and
# SDL2 (libsdl2-dev), e.g. unpacked .debs from Debian trixie or Ubuntu
# 25.10. Needs arm-linux-gnueabihf-gcc and patch. Only the surface module
# changes: the blitters (alphablit.c, simd_blitters_*.c) are in it, and the
# rest of Debian's python3-pygame 2.6.1 stays as it is.
set -e
: "${SYSROOT:?set SYSROOT to an armhf root}"
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$(mkdir -p "${1:-.}" && cd "${1:-.}" && pwd)
URL=https://files.pythonhosted.org/packages/49/cc/08bba60f00541f62aaa252ce0cfbd60aebd04616c0b9574f755b583e45ae/pygame-2.6.1.tar.gz
SHA=56fb02ead529cee00d415c3e007f75e0780c655909aaa8e8bf616ee09c9feb1f
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
cd "$W"
curl -fsSLo pygame.tar.gz "$URL"
echo "$SHA  pygame.tar.gz" | sha256sum -c - >/dev/null
tar xzf pygame.tar.gz
cd pygame-2.6.1
# sse2neon's _mm_storel_epi64 was a 16-byte aligned read-modify-write
# (bus error on unaligned rows, and it touched 8 bytes past the pixel)
patch -p1 < "$HERE/sse2neon-unaligned.patch"
CFLAGS="-O2 -g0 -fPIC -fno-strict-aliasing -fstack-protector-strong -D_REENTRANT -DNDEBUG
 -march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -DPG_ENABLE_ARM_NEON=1
 -I src_c -I src_c/include -I $SYSROOT/usr/include/python3.13 -I $SYSROOT/usr/include/SDL2
 -idirafter $SYSROOT/usr/include -idirafter $SYSROOT/usr/include/arm-linux-gnueabihf"
for f in simd_blitters_sse2 simd_blitters_avx2 surface alphablit surface_fill; do
	arm-linux-gnueabihf-gcc $CFLAGS -c src_c/$f.c -o $f.o
done
arm-linux-gnueabihf-gcc -shared -s -o "$OUT/surface.cpython-313-arm-linux-gnueabihf.so" *.o \
	-L "$SYSROOT/usr/lib/arm-linux-gnueabihf" -lSDL2 -Wl,-z,relro -Wl,-z,now
echo "built $OUT/surface.cpython-313-arm-linux-gnueabihf.so"
