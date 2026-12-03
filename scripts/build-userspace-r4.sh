#!/bin/sh
# Execute only inside the existing f60-camera-led-dev container.
# Sync src/f60-camera-tools into /work/development/r4/tools first.
set -eu
tools=/work/development/r4/tools
sysroot=/work/development/r4/sysroot
out=/work/output/r4
mkdir -p "$out"
test -s "$sysroot/usr/lib/aarch64-linux-gnu/libjpeg.a"
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static \
 -I/work/src/f60-camera/interface -I"$sysroot/usr/include" \
 -I"$sysroot/usr/include/aarch64-linux-gnu" \
 "$tools/f60_camera_test.c" "$tools/f60_isp.c" \
 "$sysroot/usr/lib/aarch64-linux-gnu/libjpeg.a" -lm -o "$out/f60-camera-test"
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static \
 -I"$sysroot/usr/include" -I"$sysroot/usr/include/aarch64-linux-gnu" \
 "$tools/test_isp.c" "$tools/f60_isp.c" \
 "$sysroot/usr/lib/aarch64-linux-gnu/libjpeg.a" -lm -o "$out/test-isp"
qemu-aarch64 "$out/test-isp" "$out/test.avi"
sha256sum "$out/f60-camera-test" "$out/test-isp"
