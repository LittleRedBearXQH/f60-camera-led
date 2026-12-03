#!/bin/sh
# Separate experimental binary; does not replace the r4 RAW implementation.
set -eu
tools=/work/development/r4/tools
sysroot=/work/development/r4/sysroot
out=/work/output/r5
mkdir -p "$out"
aarch64-linux-gnu-gcc -DF60_HARDWARE_ISP_PROBE -O2 -Wall -Wextra -Werror -static \
 -I/work/src/f60-camera/interface -I"$sysroot/usr/include" \
 -I"$sysroot/usr/include/aarch64-linux-gnu" \
 "$tools/f60_camera_test.c" "$tools/f60_isp.c" \
 "$sysroot/usr/lib/aarch64-linux-gnu/libjpeg.a" -lm -o "$out/f60-camera-isp-test"
sha256sum "$out/f60-camera-isp-test"
