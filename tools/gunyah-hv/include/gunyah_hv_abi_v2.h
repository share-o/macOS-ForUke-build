// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAFT / NOT ENABLED — GunyahHV Kernel/Userspace ABI v2 blueprint.
// Extends package/UkeGunyahAbi.h (v1, active in bt316) with:
//   - Multi-vCPU indexing (up to 8 vCPUs)
//   - Doorbell virtual IRQ injection (for interrupt-driven UART & virtio-mmio)
//   - Larger MEM_SHARE DMA bounce region (4-16 MiB) for virtio descriptors/buffers
//   - MEM_APPEND-backed 256-512 MiB Guest RAM pools
#ifndef GUNYAH_HV_ABI_V2_H
#define GUNYAH_HV_ABI_V2_H

#include <stdint.h>

#define GUNYAH_HV_ABI_VERSION_V2     2u
#define GUNYAH_HV_MAX_VCPUS          8u
#define GUNYAH_HV_MAX_IRQS           16u
#define GUNYAH_HV_MAX_RAM_SIZE_V2    (512ULL * 1024ULL * 1024ULL)
#define GUNYAH_HV_MAX_SHM_DMA_SIZE   (16ULL  * 1024ULL * 1024ULL)

// Planned IOUserClient externalMethod selectors (superset of v1 selectors 0..5)
enum GunyahHvSelectorV2 {
    // --- Active in v1 (bt316) ---
    kGunyahHvSelGetCaps      = 0, // out[6]: ready, flags, api_info, flags0, self_vmid, max_ram
    kGunyahHvSelCreateVm     = 1, // in[3]: ram_size, shm_size, ipa_base -> out[4]: vmid, ram_size, shm_ipa, shm_size
    kGunyahHvSelLoadRegion   = 2, // in[3]: guest_offset, user_addr, length
    kGunyahHvSelStartVm      = 3, // in[3]: dtb_offset, dtb_size, entry_offset -> out[4]: vcpu0_cap, err_stage, dtb_ipa, shm_ipa
    kGunyahHvSelVcpuRun      = 4, // in[3]: d0, d1, d2 (v1: vcpu0) -> out[5]: hyp_err, state, d0, d1, d2
    kGunyahHvSelDestroyVm    = 5, // out[2]: teardown_mask, last_rm_err

    // --- Planned in v2 (NOT YET IMPLEMENTED IN KERNEL) ---
    kGunyahHvSelGetVmInfo    = 6, // out[4]: vcpu_count, doorbell_count, pool_mb, abi_version
    kGunyahHvSelVcpuRunEx    = 7, // in[4]: vcpu_idx, d0, d1, d2 -> out[5]: hyp_err, state, d0, d1, d2
    kGunyahHvSelIrqInject    = 8, // in[2]: irq_index, assert_mask -> out[1]: hyp_err
    kGunyahHvSelVcpuCount    = 9,
};

// Planned clientMemoryForType() types
enum GunyahHvMemTypeV2 {
    kGunyahHvMemTypeShmDma   = 0, // MEM_SHARE region (4 KiB console or 4-16 MiB virtio DMA pool)
};

// Gunyah RM message IDs needed for v2 kernel expansion
#define GUNYAH_RM_MSG_MEM_APPEND     0x51000018u
#define GUNYAH_HCALL_DBL_SEND        0xc3000000ULL // TODO: verify exact SM7675 Gunyah DBL_SEND hypcall ID

#endif // GUNYAH_HV_ABI_V2_H
