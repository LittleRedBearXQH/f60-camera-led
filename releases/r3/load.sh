#!/bin/sh
set -eu
cd "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
sh ./check-target.sh
sha256sum -c SHA256SUMS
for module in sprd_camera sprd_flash_drv sprd_sensor f60_camsys_pd; do
 if [ -d "/sys/module/$module" ]; then
  echo "$module is already loaded; use this package's unload.sh first" >&2
  exit 1
 fi
done
if [ -L /sys/bus/platform/devices/soc:mm:mm_domain/driver ]; then
 echo 'Camera power domain already has a driver; refusing to replace it' >&2
 exit 1
fi
if [ ! -d /sys/module/unisoc_iommu ]; then modprobe unisoc-iommu; fi
pd=0 sensor=0 flash=0 camera=0 done_ok=0
cleanup() {
 if [ "$done_ok" = 0 ]; then
  [ "$camera" = 0 ] || rmmod sprd_camera || true
  [ "$flash" = 0 ] || rmmod sprd_flash_drv || true
  [ "$sensor" = 0 ] || rmmod sprd_sensor || true
  [ "$pd" = 0 ] || rmmod f60_camsys_pd || true
 fi
}
trap cleanup EXIT
insmod modules/f60_camsys_pd.ko; pd=1
insmod modules/sprd_sensor.ko; sensor=1
insmod modules/sprd_flash_drv.ko; flash=1
insmod modules/sprd_camera.ko; camera=1
test -c /dev/sprd_sensor
test -c /dev/sprd_image
test -c /dev/sprd_camera_heap
done_ok=1
echo 'Camera modules loaded. Capture manually with bin/f60-camera-test.'
