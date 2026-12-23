// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAFT ONLY — NOT ENABLED IN BUILD.
// Skeleton for VirtIO-BLK (M2: persistent rootfs disk image for Alpine/Debian Linux).
//
// Implementation checklist for next session:
//   1. Expand MEM_SHARE window (e.g. 4 MiB) in UkeGunyahAbi.h (UKE_GUNYAH_MAX_SHM_SIZE -> 16 MiB)
//      and bind it as `shared-dma-pool` (`memory-region`) on the virtio-blk FDT node.
//   2. Open host disk file (e.g. /Users/Shared/linux/rootfs.ext4) via open(path, O_RDWR).
//   3. Expose capacity_sectors = file_size / 512 at VIRTIO_MMIO_CONFIG + 0x00 (uint64_t).
//   4. On VIRTIO_MMIO_QUEUE_NOTIFY:
//        - Walk virtq_avail ring in shared DMA pool;
//        - Parse 3-descriptor chain: [header(type, sector)] -> [data buffer] -> [1B status];
//        - Execute pread() for VIRTIO_BLK_T_IN (0) or pwrite() for VIRTIO_BLK_T_OUT (1);
//        - Write status=0 (OK), advance virtq_used ring, set interrupt_status |= 1;
//        - Ring Gunyah Doorbell (M3) to raise virtio-blk SPI in Guest.
#include <stdint.h>
#include <unistd.h>
#include "virtio_mmio.h"

#define VIRTIO_BLK_T_IN    0u
#define VIRTIO_BLK_T_OUT   1u
#define VIRTIO_BLK_T_FLUSH 4u

struct virtio_blk_req_hdr {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
};

typedef struct {
    int      fd;
    uint64_t capacity_sectors;
} uke_virtio_blk_t;

static uint32_t blk_read_config(uke_virtio_dev_t *dev, uint32_t off, uint32_t sz) {
    (void)sz;
    uke_virtio_blk_t *b = (uke_virtio_blk_t *)dev->priv;
    if (off == 0) return (uint32_t)(b->capacity_sectors & 0xffffffffu);
    if (off == 4) return (uint32_t)(b->capacity_sectors >> 32);
    return 0;
}

static void blk_queue_notify(uke_virtio_dev_t *dev, uint32_t queue_idx) {
    (void)dev;
    (void)queue_idx;
    // TODO(M2): Translate desc->addr via (addr - dev->shm_base_ipa) into dev->shm_base_va,
    //           perform pread/pwrite on b->fd, update used ring, and assert IRQ.
}

const uke_virtio_ops_t kUkeVirtioBlkOps = {
    .read_config  = blk_read_config,
    .write_config = NULL,
    .queue_notify = blk_queue_notify,
};
