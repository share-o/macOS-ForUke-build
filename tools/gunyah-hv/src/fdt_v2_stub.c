// SPDX-License-Identifier: BSD-2-Clause-Patent
// STUB / NOT ENABLED — Milestones M2/M3/M4: Linux Guest FDT v2 builder skeleton.
//
// Planned additions on top of tools/gunyah/uke-vmm.c build_linux_fdt():
//   - M2: Emit /cpus/cpu@0 .. cpu@(N-1) with enable-method = "psci".
//   - M3: Emit /gunyah-vm-config/vdevices { generate = "/hypervisor"; bell-0 { ... }; }
//         and /gunyah-vm-config/interrupts { config = <&gic>; } for Doorbell SPIs.
//   - M4: Emit /reserved-memory/virtio-dma@<shm_ipa> with `compatible = "shared-dma-pool"`
//         and `qcom,label = <0x53484d31>`, then reference it via `memory-region = <&vdma>`
//         inside each /virtio_mmio@a000000 node so Linux allocates virtqueues from MEM_SHARE!
#include <stdint.h>
#include <stddef.h>
#include "../include/gunyah_hv_abi_v2.h"
#include "../include/virtio_mmio.h"

typedef struct {
    uint64_t ipa_base;
    uint64_t ram_size;
    uint64_t shm_dma_ipa;
    uint64_t shm_dma_size;
    uint64_t initrd_start;
    uint64_t initrd_end;
    uint32_t vcpu_count;
    uint32_t enable_virtio_blk;
    uint32_t enable_virtio_net;
    const char *bootargs;
} gunyah_fdt_v2_cfg_t;

size_t gunyah_build_fdt_v2(uint8_t *out, size_t max_len, const gunyah_fdt_v2_cfg_t *cfg) {
    (void)out;
    (void)max_len;
    (void)cfg;
    // TODO(M2-M4): Build multi-vCPU + Doorbell + virtio-mmio + shared-dma-pool FDT.
    return 0;
}
