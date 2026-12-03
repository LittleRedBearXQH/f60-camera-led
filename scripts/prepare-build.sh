#!/bin/sh
set -eu
cd /work
python3 src/board/devices/changxing60/prepare-kernel.py /work/src/linux
mkdir -p build/kernel
cp input/running-56.config build/kernel/.config
# Preserve the captured config; build artifacts are separate from the source.
make -C /work/src/linux O=/work/build/kernel ARCH=arm64 LLVM=-18 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- LOCALVERSION= RUSTC=false olddefconfig
make -C /work/src/linux O=/work/build/kernel ARCH=arm64 LLVM=-18 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu- LOCALVERSION= RUSTC=false -j2 Image modules
