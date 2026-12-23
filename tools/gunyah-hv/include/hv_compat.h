// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAFT / NOT ENABLED — Apple Hypervisor.framework-inspired compatibility header
// backed by UkeGunyahService (Gunyah EL2 on SM7675).
//
// Architectural note for implementers:
//   Unlike Apple Silicon HVF (where host EL2 allows direct EL1 sysreg/GPR writes
//   before first vcpu_run), Gunyah EL2 boots a Guest via RM (VM_CONFIG_IMAGE +
//   VM_INIT + VM_START) using a Guest FDT + kernel_entry_offset. Therefore:
//     - ghv_vm_create / ghv_vm_load / ghv_vm_start map cleanly to Gunyah RM.
//     - ghv_vcpu_run maps 1:1 to GH_VCPU_RUN with MMIO exit handling.
//     - Arbitrary EL1 register mutation (hv_vcpu_set_reg) is NOT supported by
//       retail Gunyah RM; boot parameters must be passed via FDT / entry_offset.
#ifndef GUNYAH_HV_COMPAT_H
#define GUNYAH_HV_COMPAT_H

#include <stdint.h>
#include <stddef.h>

typedef int32_t  ghv_return_t;
typedef uint32_t ghv_vcpu_t;

enum {
    GHV_SUCCESS          = 0,
    GHV_ERROR            = -1,
    GHV_BUSY             = -2,
    GHV_BAD_ARGUMENT     = -3,
    GHV_NO_RESOURCES     = -4,
    GHV_UNSUPPORTED      = -5,
};

typedef enum {
    GHV_EXIT_REASON_READY        = 0,
    GHV_EXIT_REASON_SLEEPING     = 1,
    GHV_EXIT_REASON_POWERED_OFF  = 2,
    GHV_EXIT_REASON_BLOCKED      = 3,
    GHV_EXIT_REASON_MMIO_READ    = 4,
    GHV_EXIT_REASON_MMIO_WRITE   = 5,
} ghv_exit_reason_t;

typedef struct {
    ghv_exit_reason_t reason;
    int64_t           hyp_err;
    uint64_t          mmio_ipa;
    uint32_t          mmio_size;
    uint64_t          mmio_data; // write value on MMIO_WRITE; fill on MMIO_READ before resume
} ghv_vcpu_exit_t;

typedef struct {
    uint64_t ram_size;
    uint64_t shm_dma_size;
    uint64_t ipa_base;
    uint32_t vcpu_count;
} ghv_vm_config_t;

// Lifecycle API (skeleton — to be backed by UkeGunyahService ABI v2)
ghv_return_t ghv_vm_create(const ghv_vm_config_t *cfg);
ghv_return_t ghv_vm_destroy(void);
ghv_return_t ghv_vm_get_shm_dma(void **host_va_out, uint64_t *guest_ipa_out, uint64_t *size_out);
ghv_return_t ghv_vm_load_memory(uint64_t guest_offset, const void *src, size_t len);
ghv_return_t ghv_vm_start(uint64_t dtb_offset, uint64_t dtb_size, uint64_t entry_offset);

// vCPU & IRQ API
ghv_return_t ghv_vcpu_create(ghv_vcpu_t *vcpu_out, uint32_t index);
ghv_return_t ghv_vcpu_run(ghv_vcpu_t vcpu, uint64_t mmio_read_val, ghv_vcpu_exit_t *exit_out);
ghv_return_t ghv_vcpu_destroy(ghv_vcpu_t vcpu);
ghv_return_t ghv_vm_inject_irq(uint32_t irq_index);

#endif // GUNYAH_HV_COMPAT_H
