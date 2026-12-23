// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAFT / NOT ENABLED — Generic virtio-mmio v2 transport skeleton for GunyahHV.
// Reference: OASIS Virtual I/O Device (VIRTIO) v1.2, Section 4.2 (Virtio Over MMIO).
//
// Planned IPA layout (unmapped in Stage-2 so Gunyah traps into MMIO_READ/WRITE):
//   0x09000000 .. 0x09000fff : PL011 UART (legacy test)
//   0x09001000 .. 0x09001fff : 16550A UART (active ttyS0 console)
//   0x0a000000 .. 0x0a0001ff : virtio-mmio slot 0 (virtio-blk)
//   0x0a000200 .. 0x0a0003ff : virtio-mmio slot 1 (virtio-net)
//   0x0a000400 .. 0x0a0005ff : virtio-mmio slot 2 (virtio-rng / virtio-9p)
#ifndef GUNYAH_HV_VIRTIO_MMIO_H
#define GUNYAH_HV_VIRTIO_MMIO_H

#include <stdint.h>
#include <stddef.h>

#define VIRTIO_MMIO_BASE             0x0a000000ULL
#define VIRTIO_MMIO_SLOT_STRIDE      0x200ULL
#define VIRTIO_MMIO_MAGIC_VALUE      0x74726976u // "virt"
#define VIRTIO_MMIO_VERSION_MODERN   2u

// Standard virtio-mmio register offsets
enum {
    VIRTIO_MMIO_REG_MAGIC_VALUE      = 0x000,
    VIRTIO_MMIO_REG_VERSION          = 0x004,
    VIRTIO_MMIO_REG_DEVICE_ID        = 0x008, // 1=net, 2=blk, 3=console, 4=rng, 9=9p
    VIRTIO_MMIO_REG_VENDOR_ID        = 0x00c,
    VIRTIO_MMIO_REG_DEVICE_FEATURES  = 0x010,
    VIRTIO_MMIO_REG_DEVICE_FEAT_SEL  = 0x014,
    VIRTIO_MMIO_REG_DRIVER_FEATURES  = 0x020,
    VIRTIO_MMIO_REG_DRIVER_FEAT_SEL  = 0x024,
    VIRTIO_MMIO_REG_QUEUE_SEL        = 0x030,
    VIRTIO_MMIO_REG_QUEUE_NUM_MAX    = 0x034,
    VIRTIO_MMIO_REG_QUEUE_NUM        = 0x038,
    VIRTIO_MMIO_REG_QUEUE_READY      = 0x044,
    VIRTIO_MMIO_REG_QUEUE_NOTIFY     = 0x050,
    VIRTIO_MMIO_REG_INTERRUPT_STATUS = 0x060,
    VIRTIO_MMIO_REG_INTERRUPT_ACK    = 0x064,
    VIRTIO_MMIO_REG_STATUS           = 0x070,
    VIRTIO_MMIO_REG_QUEUE_DESC_LOW   = 0x080,
    VIRTIO_MMIO_REG_QUEUE_DESC_HIGH  = 0x084,
    VIRTIO_MMIO_REG_QUEUE_AVAIL_LOW  = 0x090,
    VIRTIO_MMIO_REG_QUEUE_AVAIL_HIGH = 0x094,
    VIRTIO_MMIO_REG_QUEUE_USED_LOW   = 0x0a0,
    VIRTIO_MMIO_REG_QUEUE_USED_HIGH  = 0x0a4,
    VIRTIO_MMIO_REG_CONFIG_GEN       = 0x0fc,
    VIRTIO_MMIO_REG_CONFIG_BASE      = 0x100,
};

typedef struct {
    uint64_t addr;
    uint32_t len;
    uint16_t flags; // 1=NEXT, 2=WRITE, 4=INDIRECT
    uint16_t next;
} __attribute__((packed)) virtq_desc_t;

typedef struct {
    uint64_t desc_ipa;
    uint64_t avail_ipa;
    uint64_t used_ipa;
    uint32_t num;
    uint32_t ready;
    uint16_t last_avail_idx;
} virtio_queue_t;

struct virtio_mmio_dev;

typedef struct {
    uint64_t (*get_features)(struct virtio_mmio_dev *dev);
    uint64_t (*read_config)(struct virtio_mmio_dev *dev, uint64_t off, uint32_t size);
    void     (*write_config)(struct virtio_mmio_dev *dev, uint64_t off, uint32_t size, uint64_t val);
    void     (*on_queue_notify)(struct virtio_mmio_dev *dev, uint32_t queue_idx);
    void     (*on_reset)(struct virtio_mmio_dev *dev);
} virtio_device_ops_t;

typedef struct virtio_mmio_dev {
    uint32_t                   device_id;
    uint32_t                   vendor_id;
    uint64_t                   mmio_ipa;
    uint32_t                   irq_index;
    uint32_t                   status;
    uint32_t                   isr;
    uint32_t                   dev_feat_sel;
    uint32_t                   drv_feat_sel;
    uint64_t                   drv_features;
    uint32_t                   queue_sel;
    uint32_t                   queue_count;
    virtio_queue_t            *queues;
    const virtio_device_ops_t *ops;
    void                      *priv;

    // Shared DMA bounce pool window (IPA -> host VA translation)
    uint64_t                   dma_ipa_base;
    uint64_t                   dma_size;
    uint8_t                   *dma_host_va;
} virtio_mmio_dev_t;

// Translate a Guest DMA IPA inside the MEM_SHARE bounce pool to host userspace VA
static inline void *virtio_dma_to_va(const virtio_mmio_dev_t *dev, uint64_t ipa, uint64_t len) {
    if (!dev || !dev->dma_host_va) return NULL;
    if (ipa < dev->dma_ipa_base || len > dev->dma_size ||
        (ipa - dev->dma_ipa_base) > (dev->dma_size - len)) {
        return NULL;
    }
    return dev->dma_host_va + (ipa - dev->dma_ipa_base);
}

// Generic MMIO dispatch (to be implemented in M4)
uint64_t virtio_mmio_read(virtio_mmio_dev_t *dev, uint64_t off, uint32_t size);
void     virtio_mmio_write(virtio_mmio_dev_t *dev, uint64_t off, uint32_t size, uint64_t val);

#endif // GUNYAH_HV_VIRTIO_MMIO_H
