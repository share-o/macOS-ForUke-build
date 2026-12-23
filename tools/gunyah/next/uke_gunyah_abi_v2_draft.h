// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAFT ONLY — NOT ENABLED IN BUILD.
// Proposed ABI v2 extensions for UkeGunyahService (M1: Large RAM + M3: Multi-vCPU & Doorbell).
// Merge into package/UkeGunyahAbi.h when implementing M1/M3.
#ifndef UKE_GUNYAH_ABI_V2_DRAFT_H
#define UKE_GUNYAH_ABI_V2_DRAFT_H

#include <stdint.h>

// Keep selectors 0..5 binary-compatible with ABI v1 (bt313..bt316).
enum UkeGunyahSelectorV2 {
    // Existing v1 selectors:
    //   0 = GetCaps
    //   1 = CreateVm
    //   2 = LoadRegion
    //   3 = StartVm
    //   4 = VcpuRun (vCPU 0)
    //   5 = DestroyVm

    // M3 · Multi-vCPU support:
    //   in[4]:  vcpu_index, d0, d1, d2
    //   out[5]: hyp_err, state, d0, d1, d2
    kUkeGunyahSelVcpuRunEx      = 6,

    // M3 · Query VM hypervisor resources (vCPU count + Doorbell count/caps):
    //   in[0]
    //   out[4]: vcpu_count, doorbell_count, flags, reserved
    kUkeGunyahSelGetVmResources = 7,

    // M3 · Inject virtual IRQ via Gunyah Doorbell hypercall (kGhDoorbellSend):
    //   in[2]:  doorbell_index, irq_mask
    //   out[1]: hyp_err
    kUkeGunyahSelDoorbellRing   = 8,

    kUkeGunyahSelV2Count        = 9,
};

// M1 · Large memory pool & MEM_APPEND (RM msg 0x51000018) constants:
//   - Increase UKE_GUNYAH_MAX_RAM_SIZE to 512 MiB
//   - Increase kMaxGuestChunks in UkeGunyahProbe.cpp from 12 -> 64 (supports up to 512 MiB in 8 MiB chunks)
//   - When chunkCount > 12:
//       1) Send MEM_LEND (0x51000012) with flags = 0x02 (GH_RM_MEM_SHARE_APPEND) for first 12 chunks
//       2) Send MEM_APPEND (0x51000018) with mem_handle for remaining chunks (up to 12/packet)
//       3) Last MEM_APPEND packet sets flags = 0x01 (GH_RM_MEM_APPEND_END)
#define UKE_GUNYAH_V2_RM_MSG_MEM_APPEND   0x51000018u
#define UKE_GUNYAH_V2_MAX_VCPUS           4u
#define UKE_GUNYAH_V2_MAX_DOORBELLS       8u
#define UKE_GUNYAH_V2_MAX_RAM_SIZE        (512ULL * 1024ULL * 1024ULL)

// Gunyah RM resource types returned by VM_GET_HYP_RESOURCES (0x56000020):
//   type == 0: Doorbell TX (host -> guest IRQ injection)
//   type == 1: Doorbell RX (guest -> host notification)
//   type == 4: vCPU capability ID
#define UKE_GUNYAH_RM_RES_BELL_TX         0u
#define UKE_GUNYAH_RM_RES_BELL_RX         1u
#define UKE_GUNYAH_RM_RES_VCPU            4u

#endif // UKE_GUNYAH_ABI_V2_DRAFT_H
