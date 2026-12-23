// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAFT ONLY — NOT ENABLED IN BUILD.
// Skeleton for VirtIO-NET (M4: Linux Guest networking via macOS utun or slirp user-mode NAT).
//
// Implementation checklist for next session:
//   1. Backend choice:
//        - Option A (Zero root NAT config): Embed libslirp / lwip user-mode TCP/UDP/DNS NAT.
//        - Option B (Native macOS): Open PF_SYSTEM utun socket (`com.apple.net.utun_control`)
//          and enable IP forwarding + pf NAT on host en0.
//   2. Expose 6-byte MAC address (e.g. 52:54:00:76:75:01) at VIRTIO_MMIO_CONFIG + 0x00.
//   3. Queue 0 = RX (host -> guest packets), Queue 1 = TX (guest -> host packets).
//   4. Strip/prepend 12-byte `virtio_net_hdr_v1` on each Ethernet frame.
#include <stdint.h>
#include "virtio_mmio.h"

typedef struct {
    int     utun_fd;
    uint8_t mac[6];
} uke_virtio_net_t;

static uint32_t net_read_config(uke_virtio_dev_t *dev, uint32_t off, uint32_t sz) {
    (void)sz;
    uke_virtio_net_t *n = (uke_virtio_net_t *)dev->priv;
    if (off < 6) return n->mac[off];
    return 0;
}

static void net_queue_notify(uke_virtio_dev_t *dev, uint32_t queue_idx) {
    (void)dev;
    (void)queue_idx;
    // TODO(M4): For TX (queue 1), read frame from shared DMA pool and forward to utun/slirp.
    //           For RX (queue 0), drain host socket into guest RX descriptors and raise Doorbell IRQ.
}

const uke_virtio_ops_t kUkeVirtioNetOps = {
    .read_config  = net_read_config,
    .write_config = NULL,
    .queue_notify = net_queue_notify,
};
