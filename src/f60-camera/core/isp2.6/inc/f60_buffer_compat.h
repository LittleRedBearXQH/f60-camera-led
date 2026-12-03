#ifndef F60_BUFFER_COMPAT_H
#define F60_BUFFER_COMPAT_H
/* SPDX-License-Identifier: GPL-2.0-only */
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

#endif
