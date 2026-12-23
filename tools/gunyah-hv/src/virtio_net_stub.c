// SPDX-License-Identifier: BSD-2-Clause-Patent
// STUB / NOT ENABLED — Milestone M5: virtio-net (device_id=1) over virtio-mmio v2.
//
// Implementation checklist for M5:
//   1. Backend options on macOS 27.3:
//      - Option A (zero-root): User-mode TCP/UDP NAT (libslirp / lwIP) on macOS sockets.
//      - Option B (root): macOS utun / vmnet bridge for direct L2/L3 routing.
//   2. Queues:
//      - queue 0 (RX): host pushes incoming Ethernet frames (prefixed with 12-byte virtio_net_hdr_v1)
//                      into Guest RX buffers and triggers ghv_vm_inject_irq().
//      - queue 1 (TX): Guest notifies outgoing Ethernet frames; host forwards to NAT/utun.
//   3. Config space (offset 0x100): 6-byte MAC address + uint16_t status (LINK_UP=1).
#include <stdint.h>
#include "../include/virtio_mmio.h"
#include "../include/hv_compat.h"

#define VIRTIO_ID_NET         1u
#define VIRTIO_NET_F_MAC      (1ULL << 5)
#define VIRTIO_NET_F_STATUS   (1ULL << 16)

typedef struct {
    uint8_t  flags;
    uint8_t  gso_type;
    uint16_t hdr_len;
    uint16_t gso_size;
    uint16_t csum_start;
    uint16_t csum_offset;
    uint16_t num_buffers;
} __attribute__((packed)) virtio_net_hdr_v1_t;

typedef struct {
    uint8_t mac[6];
    int     backend_fd;
} virtio_net_priv_t;

static uint64_t net_get_features(virtio_mmio_dev_t *dev) {
    (void)dev;
    return (1ULL << 32) | VIRTIO_NET_F_MAC | VIRTIO_NET_F_STATUS;
}

static void net_on_queue_notify(virtio_mmio_dev_t *dev, uint32_t queue_idx) {
    (void)dev;
    (void)queue_idx;
    // TODO(M5): Drain TX queue (1) to NAT/utun; refill RX queue (0) on backend readability.
}

const virtio_device_ops_t kVirtioNetOpsStub = {
    .get_features    = net_get_features,
    .read_config     = NULL,
    .write_config    = NULL,
    .on_queue_notify = net_on_queue_notify,
    .on_reset        = NULL,
};
