#!/bin/sh
set -eu
cd /work
while [ ! -f logs/kernel-build.exit ]; do sleep 10; done
if [ "$(cat logs/kernel-build.exit)" != 0 ]; then
 echo 'Full kernel build failed; refusing to generate a release module cohort.'
 exit 1
fi
test -s build/kernel/Module.symvers
test -s build/kernel/vmlinux
mkdir -p output/modules build/vendor-flash
kmake() {
 make -C /work/src/linux O=/work/build/kernel ARCH=arm64 LLVM=-18 LLVM_IAS=1 \
  CROSS_COMPILE=aarch64-linux-gnu- RUSTC=false LOCALVERSION= "$@"
}
kmake M=/work/src/f60-flash -j2 modules
kmake M=/work/src/f60-camsys-pd -j2 modules
kmake M=/work/src/f60-camera/sensor BSP_BOARD_CAMERA_MODULE_CSI_VERSION=receiver_r3p1v2 -j2 modules
kmake M=/work/src/f60-camera/flash/flash_drv MO=/work/build/vendor-flash -j2 modules
kmake M=/work/src/f60-camera/core BSP_BOARD_CAMERA_MODULE_CSI_VERSION=receiver_r3p1v2 \
 BSP_BOARD_CAMERA_MODULE_ISP_VERSION=isp2.6 BSP_BOARD_CAMERA_MODULE_ISP_ADAPT_VERSION=qogirn6pro \
 "KBUILD_EXTRA_SYMBOLS=/work/src/f60-camera/sensor/Module.symvers /work/build/vendor-flash/Module.symvers" -j2 modules
for path in src/f60-flash/f60_ump9620_torch.ko src/f60-camsys-pd/f60_camsys_pd.ko \
 src/f60-camera/sensor/sprd_sensor.ko build/vendor-flash/sprd_flash_drv.ko src/f60-camera/core/sprd_camera.ko; do
 cp "$path" output/modules/
done
for path in output/modules/*.ko; do
 llvm-objcopy-18 --strip-debug --remove-section=.BTF --remove-section=.BTF.ext "$path"
 modinfo "$path"
done
sha256sum output/modules/*.ko > output/modules.sha256
echo 'All external modules compiled and linked against the complete matching-config kernel build.'
