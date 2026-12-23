// SPDX-License-Identifier: BSD-2-Clause-Patent
// STUB / NOT ENABLED — Milestone M2: Multi-vCPU pthread scheduler skeleton.
//
// Implementation checklist for M2:
//   1. Kernel (UkeGunyahProbe.cpp):
//      - Store all VCPU CapIDs (entry[0] == 4) returned by VM_GET_HYP_RESOURCES
//        into vm->vcpuCapIds[GUNYAH_HV_MAX_VCPUS] and record vm->vcpuCount.
//      - Add selector kGunyahHvSelVcpuRunEx(vcpu_idx, d0, d1, d2).
//   2. Userspace (this file):
//      - Spawn one pthread per vCPU (0..vcpu_count-1).
//      - Secondary vCPUs initially return GHV_EXIT_REASON_POWERED_OFF or
//        GHV_EXIT_REASON_BLOCKED until Linux brings them online via PSCI CPU_ON.
//      - Serialize MMIO device accesses (UART / virtio-mmio) with a device mutex.
#include <pthread.h>
#include <stdint.h>
#include "../include/hv_compat.h"

typedef struct {
    ghv_vcpu_t      vcpu;
    uint32_t        index;
    pthread_t       thread;
    volatile int   *stop_flag;
    pthread_mutex_t *mmio_lock;
} gunyah_vcpu_worker_t;

static void *vcpu_worker_main(void *arg) {
    gunyah_vcpu_worker_t *w = (gunyah_vcpu_worker_t *)arg;
    (void)w;
    // TODO(M2): Loop ghv_vcpu_run(w->vcpu, in_d0, &ex), dispatch MMIO under w->mmio_lock.
    return NULL;
}

int gunyah_vcpu_pool_start(uint32_t vcpu_count) {
    (void)vcpu_count;
    (void)vcpu_worker_main;
    return GHV_UNSUPPORTED;
}
