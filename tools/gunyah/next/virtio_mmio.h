// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAFT ONLY — NOT ENABLED IN BUILD.
// Minimal VirtIO-MMIO v2 (modern) transport skeleton for uke-vmm.
// Reference: OASIS VirtIO 1.2 specification §4.2 (Virtio Over MMIO).
#ifndef UKE_VIRTIO_MMIO_H
#define UKE_VIRTIO_MMIO_H

#include <stdint.h>
#include <stddef.h>

// Suggested unmapped IPA layout for VirtIO-MMIO devices in uke-vmm FDT:
//   0x0a000000 .. 0x0a0001ff : virtio-blk (512 B)
//   0x0a000200 .. 0x0a0003ff : virtio-net (512 B)
//   0x0a000400 .. 0x0a0005ff : virtio-rng / virtio-console (512 B)
#define UKE_VIRTIO_MMIO_BASE      0x0a000000ULL
#define UKE_VIRTIO_MMIO_STRIDE    0x00000200ULL

#define VIRTIO_MMIO_MAGIC         0x74726976u // "virt"
#define VIRTIO_MMIO_VERSION       2u          // Modern VirtIO-MMIO
#define VIRTIO_MMIO_VENDOR_ID     0x554b4531u // "UKE1"

// VirtIO Device IDs
#define VIRTIO_ID_NET             1u
#define VIRTIO_ID_BLOCK           2u
#define VIRTIO_ID_CONSOLE         3u
#define VIRTIO_ID_RNG             4u

// VirtIO-MMIO register offsets
#define VIRTIO_MMIO_MAGIC_VALUE         0x000
#define VIRTIO_MMIO_VERSION_REG         0x004
#define VIRTIO_MMIO_DEVICE_ID           0x008
#define VIRTIO_MMIO_VENDOR_ID_REG       0x00c
#define VIRTIO_MMIO_DEVICE_FEATURES     0x010
#define VIRTIO_MMIO_DEVICE_FEATURES_SEL 0x014
#define VIRTIO_MMIO_DRIVER_FEATURES     0x020
#define VIRTIO_MMIO_DRIVER_FEATURES_SEL 0x024
#define VIRTIO_MMIO_QUEUE_SEL           0x030
#define VIRTIO_MMIO_QUEUE_NUM_MAX       0x034
#define VIRTIO_MMIO_QUEUE_NUM           0x038
#define VIRTIO_MMIO_QUEUE_READY         0x044
#define VIRTIO_MMIO_QUEUE_NOTIFY        0x050
#define VIRTIO_MMIO_INTERRUPT_STATUS    0x060
#define VIRTIO_MMIO_INTERRUPT_ACK       0x064
#define VIRTIO_MMIO_STATUS              0x070
#define VIRTIO_MMIO_QUEUE_DESC_LOW      0x080
#define VIRTIO_MMIO_QUEUE_DESC_HIGH     0x084
#define VIRTIO_MMIO_QUEUE_AVAIL_LOW     0x090
#define VIRTIO_MMIO_QUEUE_AVAIL_HIGH    0x094
#define VIRTIO_MMIO_QUEUE_USED_LOW      0x0a0
#define VIRTIO_MMIO_QUEUE_USED_HIGH     0x0a4
#define VIRTIO_MMIO_CONFIG_GENERATION   0x0fc
#define VIRTIO_MMIO_CONFIG              0x100

// Split Virtqueue descriptor (16 bytes)
struct virtq_desc {
    uint64_t addr;   // Guest IPA (note: requires shared memory or bounce buffer on Gunyah LEND!)
    uint32_t len;
    uint16_t flags;  // 1=NEXT, 2=WRITE, 4=INDIRECT
    uint16_t next;
};

#define VIRTQ_DESC_F_NEXT     1u
#define VIRTQ_DESC_F_WRITE    2u

// IMPORTANT GUNYAH ARCHITECTURE NOTE:
//   Main Guest RAM is lent exclusively via MEM_LEND (Host cannot directly dereference Guest RAM PA).
//   To let userspace virtio-mmio read/write Virtqueues & DMA buffers cleanly on SM7675 Gunyah:
//   Option A (Recommended): Declare a larger MEM_SHARE DMA bounce region (e.g. 4-16 MiB) in FDT
//            `/reserved-memory` with `compatible = "shared-dma-pool"; reusable;` and bind
//            `memory-region = <&virtio_dma>;` on each `virtio_mmio@a000xxx` node!
//            Linux's `dma-direct` / `swiotlb` will automatically place all virtio descriptors & DMA
//            buffers inside that MEM_SHARE window, which uke-vmm maps zero-copy via IOConnectMapMemory64!
//   Option B: Investigate whether SM7675 RM accepts MEM_SHARE for secondary non-image RAM regions.

typedef struct uke_virtio_dev uke_virtio_dev_t;

typedef struct {
    uint32_t (*read_config)(uke_virtio_dev_t *dev, uint32_t off, uint32_t sz);
    void     (*write_config)(uke_virtio_dev_t *dev, uint32_t off, uint32_t sz, uint32_t val);
    void     (*queue_notify)(uke_virtio_dev_t *dev, uint32_t queue_idx);
} uke_virtio_ops_t;

struct uke_virtio_dev {
    uint32_t device_id;
    uint64_t device_features;
    uint64_t driver_features;
    uint32_t features_sel;
    uint32_t driver_features_sel;
    uint32_t queue_sel;
    uint32_t status;
    uint32_t interrupt_status;
    uint32_t irq_doorbell_idx; // M3: doorbell index for IRQ injection
    void    *shm_base_va;      // Host VA of MEM_SHARE DMA pool
    uint64_t shm_base_ipa;     // Guest IPA of MEM_SHARE DMA pool
    uint64_t shm_size;
    const uke_virtio_ops_t *ops;
    void    *priv;
};

uint64_t uke_virtio_mmio_read(uke_virtio_dev_t *dev, uint64_t off, uint64_t sz);
void     uke_virtio_mmio_write(uke_virtio_dev_t *dev, uint64_t off, uint64_t sz, uint64_t val);

#endif // UKE_VIRTIO_MMIO_H
