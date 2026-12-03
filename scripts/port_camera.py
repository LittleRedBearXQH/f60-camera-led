#!/usr/bin/env python3
"""Apply Linux 6.18 API changes to a pinned Android 5.4 camera copy.

Run once on /work/src/f60-camera; originals remain in vendor-t and bsp.
"""
from pathlib import Path
import re,shutil
root=Path('/work/src/f60-camera')
donor=Path('/work/src/camera-6.18/source/camera/cam_sys')
inc=root/'core/isp2.6/inc'
src=root/'core/isp2.6/src'

# The kernel's private IOMMU API requires its system_heap_buffer layout.
# Use the existing 6.18 port's real exporter, never cast an arbitrary DMA-BUF.
shutil.copyfile(donor/'inc/cam_system_buffer.h',inc/'cam_system_buffer.h')
shutil.copyfile(donor/'src/cam_system_buffer.c',src/'cam_system_buffer.c')

for p in root.rglob('*'):
    if p.suffix not in ('.c','.h') or '.git' in p.parts:continue
    text=p.read_text(errors='surrogateescape')
    text=re.sub(r'\bstruct timespec\b','struct timespec64',text)
    text=re.sub(r'\bstruct timeval\b','struct __kernel_old_timeval',text)
    text=text.replace('ktime_get_ts(', 'ktime_get_ts64(').replace('get_monotonic_boottime(', 'ktime_get_boottime_ts64(')
    text=text.replace('ktime_to_timeval(', 'f60_ktime_to_timeval(')
    text=text.replace('devm_ioremap_nocache(', 'devm_ioremap(').replace('ioremap_nocache(', 'ioremap(')
    text=text.replace('PDE_DATA(', 'pde_data(')
    p.write_text(text,errors='surrogateescape')

p=root/'sensor/sprd_sensor_core.c'
t=p.read_text()
t=re.sub(r'^#include <\.\./.*hardware_info.h>.*\n','',t,flags=re.M)
t=re.sub(r'\n\s*void __iomem\s+\*addr_scl0;','',t)
t=re.sub(r'\n\s*addr_scl0 = ioremap\(0x647106b8, 128\);\s*if \(addr_scl0\) \{.*?\n\s*\}','',t,flags=re.S)
t=re.sub(r'^.*after write,pull down scl0/sda0.*\n','',t,flags=re.M)
# Remove OEM reporting sysfs with unchecked memcpy and unrelated hardware_info.
t=t[:t.index('static char _sensor_type_info')] + t[t.index('static int sprd_sensor_core_module_init'):]
t=re.sub(r'\n\s*ret = device_create_file\(sensor_dev.this_device,.*?pr_err\("fail to create sensor (?:name|sn) list file"\);','',t,flags=re.S)
t=re.sub(r'\n\s*device_remove_file\(sensor_dev.this_device,\s*&dev_attr_camera_sensor_(?:name|SN)\);','',t)
t=t.replace('MODULE_SOFTDEP("pre: hardware_info");','')
t=t.replace('wakeup_source_create("Camera Sensor Wakeup Source")','wakeup_source_register(NULL, "Camera Sensor Wakeup Source")')
t=t.replace('\twakeup_source_add(p_data->ws);','\tif (!p_data->ws) { kfree(p_data); return -ENOMEM; }')
t=t.replace('wakeup_source_remove(p_data->ws);','').replace('wakeup_source_destroy(p_data->ws);','wakeup_source_unregister(p_data->ws);')
t=t.replace('ret = pm_runtime_get_sync(&p_dev->i2c_info->dev);', '''ret = pm_runtime_resume_and_get(&p_dev->i2c_info->dev);
        if (ret < 0) {
            atomic_dec(&p_mod->total_users);
            goto exit;
        }
        ret = 0;''')
t=t.replace('csi_api_mipi_phy_cfg();','/* CSI PHY configuration is deferred until explicit sensor use. */')
p.write_text(t)

p=root/'sensor/sprd_sensor_drv.c'
t=p.read_text()
t=t.replace('static int sprd_sensor_probe(struct i2c_client *client,\n\t\t\tconst struct i2c_device_id *id)', 'static int sprd_sensor_probe(struct i2c_client *client)')
t=t.replace('id->name','client->name')
t=t.replace('static int sprd_sensor_remove(struct i2c_client *client)', 'static void sprd_sensor_remove(struct i2c_client *client)')
start=t.index('static void sprd_sensor_remove(')
end=t.index('static const struct of_device_id',start)
block=t[start:end].replace('\treturn 0;','\tpm_runtime_disable(&client->dev);')
t=t[:start]+block+t[end:]
p.write_text(t)

# Kbuild 6.18 external source path and common API helpers.
for p in (root/'sensor/Kbuild',root/'core/Kbuild',root/'flash/flash_drv/Kbuild'):
    t=p.read_text().replace('KO_MODULE_PATH := $(src)','KO_MODULE_PATH := $(M)')
    t=t.replace('$(patsubst $(src)/%.c','$(patsubst $(KO_MODULE_PATH)/%.c')
    t+='\nccflags-y += -include $(M)/'+ ('../' if 'sensor' in p.parts else '../../' if 'flash' in p.parts else '../') +'f60_compat.h\n'
    p.write_text(t)

(root/'f60_compat.h').write_text('''/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef F60_COMPAT_H
#define F60_COMPAT_H
#include <linux/timekeeping.h>
#include <linux/math64.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <uapi/linux/time_types.h>
static inline struct __kernel_old_timeval f60_ktime_to_timeval(ktime_t value)
{
    struct __kernel_old_timeval result;
    s32 rem;
    result.tv_sec = div_s64_rem(ktime_to_ns(value), NSEC_PER_SEC, &rem);
    result.tv_usec = rem / NSEC_PER_USEC;
    return result;
}
#endif
''')

p=inc/'cam_buf.h';t=p.read_text().replace('#include <linux/types.h>','#include <linux/types.h>\n#include <linux/iosys-map.h>')
t=t.replace('struct dma_buf *dmabuf_p[3];','struct dma_buf *dmabuf_p[3];\n\tstruct iosys_map kernel_maps[3];')
p.write_text(t)

p=inc/'cam_porting.h';t=p.read_text().replace('#include <linux/ion.h>','#include <linux/dma-buf.h>\n#include "cam_system_buffer.h"')
p.write_text(t)
p=src/'cam_porting.c';t=p.read_text().replace('return ion_alloc(len, heap_id_mask, flags);','return cam_system_buffer_alloc(len, O_RDWR | O_CLOEXEC);')
t=t.replace('return timespec64_to_timespec(timespec64_sub(\n\t\t\t\ttimespec_to_timespec64(lhs),\n\t\t\t\ttimespec_to_timespec64(rhs)));','return timespec64_sub(lhs, rhs);')
p.write_text(t)

p=src/'cam_buf.c';t=p.read_text().replace('#include <linux/sprd_ion.h>','#include "f60_buffer_compat.h"')
t=t.replace('sprd_ion_get_buffer(', 'f60_buffer_get(').replace('sprd_ion_get_phys_addr(', 'f60_buffer_phys(')
t=re.sub(r'buf_info->addr_k\[i\] = \(unsigned long\)\s*sprd_ion_map_kernel\(buf_info->dmabuf_p\[i\], 0\);', '''ret = dma_buf_vmap_unlocked(buf_info->dmabuf_p[i], &buf_info->kernel_maps[i]);
        buf_info->addr_k[i] = ret ? 0 : (unsigned long)buf_info->kernel_maps[i].vaddr;''', t)
t=t.replace('sprd_ion_unmap_kernel(buf_info->dmabuf_p[i], 0);','''if (buf_info->addr_k[i])
            dma_buf_vunmap_unlocked(buf_info->dmabuf_p[i], &buf_info->kernel_maps[i]);''')
t=t.replace('if (buf_info->buf_sec)\n\t\theap_type', 'if (buf_info->buf_sec || !iommu_enable)\n        return -EOPNOTSUPP;\n\tif (buf_info->buf_sec)\n\t\theap_type')
p.write_text(t)

(inc/'f60_buffer_compat.h').write_text('''/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/dma-buf.h>
#include "cam_system_buffer.h"
/* Legacy heap constants stay internal; allocations use our checked exporter. */
#define ION_FLAG_CACHED 1
#define ION_HEAP_ID_MASK_CAM 1
#define ION_HEAP_ID_MASK_SYSTEM 2
#define ION_HEAP_ID_MASK_MM 4
static inline int f60_buffer_get(int fd, struct dma_buf *db, void **buf, size_t *size)
{
    struct dma_buf *owned = NULL;
    if (!db) {
        owned = dma_buf_get(fd);
        if (IS_ERR(owned)) return PTR_ERR(owned);
        db = owned;
    }
    *buf = cam_system_buffer_iommu_data(db);
    *size = db->size;
    if (owned) dma_buf_put(owned);
    return *buf ? 0 : -EOPNOTSUPP;
}
static inline int f60_buffer_phys(int fd, struct dma_buf *db,
                                 unsigned long *addr, size_t *size)
{
    return -EOPNOTSUPP; /* No physical or secure heap is implemented. */
}
''')

# Expose allocation FDs through a native misc device (DMA_HEAP_IOCTL_ALLOC).
p=src/'cam_core.c';t=p.read_text()
t='#include "cam_system_buffer.h"\n'+t
t=t.replace('ret = misc_register(&image_dev);','''ret = cam_system_heap_register(&pdev->dev);
    if (ret) { kfree(group); return ret; }
    ret = misc_register(&image_dev);''')
t=t.replace('pr_err("fail to register misc devices, ret %d\\n", ret);','pr_err("fail to register misc devices, ret %d\\n", ret);\n        cam_system_heap_unregister();')
t=t.replace('misc_deregister(&image_dev);','misc_deregister(&image_dev);\n    cam_system_heap_unregister();')
t=re.sub(r'wakeup_source_create\("Camdrv Wakeuplock"\)', 'wakeup_source_register(&pdev->dev, "Camdrv Wakeuplock")', t)
t=t.replace('wakeup_source_add(group->ws);','if (!group->ws) { ret = -ENOMEM; goto probe_pw_fail; }')
t=t.replace('wakeup_source_remove(group->ws);','').replace('wakeup_source_destroy(group->ws);','wakeup_source_unregister(group->ws);')
t=t.replace('static int camcore_remove(struct platform_device *pdev)', 'static void camcore_remove(struct platform_device *pdev)')
start=t.index('static void camcore_remove(');end=t.index('static const struct of_device_id',start)
block=t[start:end].replace('return -EFAULT;','return;').replace('return 0;','return;')
t=t[:start]+block+t[end:]
p.write_text(t)
print('Applied initial 6.18 port; compile and runtime verification still required')
