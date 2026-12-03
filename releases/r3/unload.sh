#!/bin/sh
set -eu
for module in sprd_camera sprd_flash_drv sprd_sensor f60_camsys_pd; do
 if [ -d "/sys/module/$module" ]; then rmmod "$module"; fi
done
echo 'Camera test modules unloaded; the system IOMMU was left loaded.'
