// SPDX-License-Identifier: BSD-2-Clause-Patent
// STUB / NOT ENABLED — Milestone M4: virtio-blk (device_id=2) over virtio-mmio v2.
//
// Implementation checklist for M4:
//   1. Backed by a host raw disk image (open/pread/pwrite/fsync, e.g. rootfs.ext4).
//   2. Config space (offset 0x100): uint64_t capacity (in 512-byte sectors).
//   3. Request queue (queue 0) descriptor chain inside MEM_SHARE DMA pool:
//        desc[0]: struct virtio_blk_outhdr { uint32_t type, ioprio; uint64_t sector; }
//        desc[1..k]: data buffer(s) (READ from disk if WRITE flag set, else WRITE to disk)
//        desc[last]: uint8_t status (0=OK, 1=IOERR, 2=UNSUPP)
//   4. Update used ring, set dev->isr |= 1, call ghv_vm_inject_irq(dev->irq_index).
#include <stdint.h>
#include "../include/virtio_mmio.h"
#include "../include/hv_compat.h"

#define VIRTIO_ID_BLOCK      2u
#define VIRTIO_BLK_T_IN      0u
#define VIRTIO_BLK_T_OUT     1u
#define VIRTIO_BLK_T_FLUSH   4u

typedef struct {
    uint32_t type;
    uint32_t ioprio;
    uint64_t sector;
} __attribute__((packed)) virtio_blk_req_hdr_t;

typedef struct {
    int      fd;
    uint64_t capacity_sectors;
} virtio_blk_priv_t;

static uint64_t blk_get_features(virtio_mmio_dev_t *dev) {
    (void)dev;
    return (1ULL << 32); // VIRTIO_F_VERSION_1
}

static uint64_t blk_read_config(virtio_mmio_dev_t *dev, uint64_t off, uint32_t size) {
    const virtio_blk_priv_t *p = (const virtio_blk_priv_t *)dev->priv;
    if (!p || size == 0) return 0;
    if (off == 0) return (uint32_t)(p->capacity_sectors & 0xffffffffu);
    if (off == 4) return (uint32_t)(p->capacity_sectors >> 32);
    return 0;
}

static void blk_on_queue_notify(virtio_mmio_dev_t *dev, uint32_t queue_idx) {
    (void)dev;
    (void)queue_idx;
    // TODO(M4): Walk avail ring via virtio_dma_to_va(), execute pread/pwrite, push used ring, inject IRQ.
}

const virtio_device_ops_t kVirtioBlkOpsStub = {
    .get_features    = blk_get_features,
    .read_config     = blk_read_config,
    .write_config    = NULL,
    .on_queue_notify = blk_on_queue_notify,
    .on_reset        = NULL,
};
