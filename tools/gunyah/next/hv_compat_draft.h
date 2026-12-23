// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAFT ONLY — NOT ENABLED IN BUILD.
// Architectural mapping between Apple Hypervisor.framework (HVF) and UkeGunyahService.
//
// IMPORTANT DESIGN BOUNDARY:
//   Apple HVF gives the host VMM direct EL2 control over every guest CPU register
//   (hv_vcpu_set_reg / hv_vcpu_set_sys_reg) and arbitrary guest physical memory mapping.
//   Qualcomm Gunyah EL2 instead uses a Resource Manager (RM) Proxy-VM model:
//     - Guest memory is lent/shared via RM parcels before VM_INIT.
//     - Initial PC / x0 (DTB) / EL1 state are initialized by RM from the Guest FDT
//       (VM_CONFIG_IMAGE + VM_INIT), NOT via per-register hypercalls.
//     - Host schedules vCPUs via GH_VCPU_RUN and handles unmapped MMIO exits.
//
//   Therefore:
//     * 1:1 mappable to Gunyah:
//         - hv_vm_create() / hv_vm_destroy()   -> kUkeGunyahSelCreateVm / DestroyVm
//         - hv_vm_map()                        -> kUkeGunyahSelLoadRegion (pre-start) + SHM map
//         - hv_vcpu_create() / hv_vcpu_run()   -> kUkeGunyahSelStartVm + VcpuRunEx
//         - MMIO exit handling                 -> UKE_GUNYAH_VCPU_MMIO_READ / WRITE
//         - IRQ injection                      -> kUkeGunyahSelDoorbellRing (M3)
//     * NOT directly supported by retail Gunyah EL2:
//         - Arbitrary mid-flight hv_vcpu_get_reg() / hv_vcpu_set_reg() (except MMIO data in d0..d2)
//         - Dynamic stage-2 unmap/remap after VM_START (requires RM memparcel lifecycle)
//
//   Recommended upstream VMM targets for this layer:
//     1. Native uke-vmm (fastest, zero impedance mismatch, already boots Linux 6.12!)
//     2. crosvm (already has a first-class `hypervisor/src/gunyah/` backend in Rust!)
//     3. QEMU with a dedicated `-accel gunyah` accelerator backend.
#ifndef UKE_HV_COMPAT_DRAFT_H
#define UKE_HV_COMPAT_DRAFT_H

#include <stdint.h>

typedef int32_t uke_hv_return_t;

#define UKE_HV_SUCCESS          0
#define UKE_HV_ERROR           (-1)
#define UKE_HV_UNSUPPORTED     (-2)

// Placeholder signatures for future libuke_hv.dylib if bridging to crosvm/QEMU:
uke_hv_return_t uke_hv_compat_vm_create(uint64_t ram_bytes, uint64_t shm_bytes);
uke_hv_return_t uke_hv_compat_vm_destroy(void);
uke_hv_return_t uke_hv_compat_vcpu_run(uint32_t vcpu_idx, uint64_t *exit_reason,
                                       uint64_t *mmio_addr, uint64_t *mmio_size, uint64_t *mmio_val);
uke_hv_return_t uke_hv_compat_irq_raise(uint32_t doorbell_idx, uint64_t mask);

#endif // UKE_HV_COMPAT_DRAFT_H
