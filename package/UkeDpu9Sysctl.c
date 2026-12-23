// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sysctl interface for SM7675 DPU 9.x UBWC 4.0 direct scanout (matches UniXNU-sheng BootDiagExport.c ABI):
//   - hw.unixnu_dpu_ubwc_scanout (RW int: 0=off, 1=apps, 2=all)
//   - kern.unixnu_dpu9_ubwc_diag (RD string: live MDSS UBWC 4.0 register & flip diagnostics)
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/kauth.h>
#include <libkern/libkern.h>
#include <stdint.h>
#include <stdbool.h>

extern volatile int32_t native_dpu9_ubwc_mode;
extern volatile int32_t native_dpu9_stats[16];
extern volatile uint32_t native_dpu9_ubwc_diag[10];
extern volatile int32_t native_gpu_dcvs_ext[8];
extern volatile uint32_t native_cpufreq_sched_ext[8];
extern bool native_dpu_ubwc_ready(void);

static int uke_dpu_ubwc_scanout_sysctl SYSCTL_HANDLER_ARGS {
#pragma unused(oidp, arg1, arg2)
    const bool ready = native_dpu_ubwc_ready();
    int value = ready ? (int)__atomic_load_n(&native_dpu9_ubwc_mode, __ATOMIC_ACQUIRE) : 0;
    const int error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) return error;
    if (kauth_cred_getuid(kauth_cred_get()) != 0) return EPERM;
    if (value < 0 || value > 2) return EINVAL;
    if (value && !ready) return ENOTSUP;
    __atomic_store_n(&native_dpu9_ubwc_mode, (int32_t)value, __ATOMIC_RELEASE);
    return 0;
}

SYSCTL_PROC(_hw, OID_AUTO, unixnu_dpu_ubwc_scanout,
            CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
            NULL, 0, uke_dpu_ubwc_scanout_sysctl, "I",
            "Enable DPU UBWC 4.0 direct scanout (0=off, 1=apps, 2=all)");

static int uke_dpu9_ubwc_diag_sysctl SYSCTL_HANDLER_ARGS {
#pragma unused(oidp, arg1, arg2)
    char buf[256];
    const int n = snprintf(buf, sizeof(buf),
        "reg=%d ready=%u mode=%d dec=0x%08x mdss144=0x%08x ctrl2=0x%08x pred=0x%08x hbb=%u flips=%u errs=%u errmask=0x%x entries=%u",
        (int)native_dpu9_stats[0],
        native_dpu_ubwc_ready() ? 1u : 0u,
        (int)__atomic_load_n(&native_dpu9_ubwc_mode, __ATOMIC_ACQUIRE),
        native_dpu9_ubwc_diag[1],
        native_dpu9_ubwc_diag[2],
        native_dpu9_ubwc_diag[3],
        native_dpu9_ubwc_diag[4],
        native_dpu9_ubwc_diag[9],
        native_dpu9_ubwc_diag[5],
        native_dpu9_ubwc_diag[6],
        native_dpu9_ubwc_diag[7],
        native_dpu9_ubwc_diag[8]);
    if (n <= 0) return ENOTSUP;
    const size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, len + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, unixnu_dpu9_ubwc_diag,
            CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
            NULL, 0, uke_dpu9_ubwc_diag_sysctl, "A",
            "SM7675 DPU 9.x UBWC 4.0 live diagnostics");

static int uke_gpu_dcvs_sysctl SYSCTL_HANDLER_ARGS {
#pragma unused(oidp, arg1, arg2)
    char buf[256];
    const int32_t mc = native_gpu_dcvs_ext[5];
    const int n = (mc == (-2147483647 - 1))
        ? snprintf(buf, sizeof(buf),
            "lvl=%d mhz=%d busy=%d%% active_floor=%d eff_top=%d temp=na early_wakes=%d therm_caps=%d",
            native_gpu_dcvs_ext[0], native_gpu_dcvs_ext[1], native_gpu_dcvs_ext[2],
            native_gpu_dcvs_ext[3], native_gpu_dcvs_ext[4], native_gpu_dcvs_ext[6], native_gpu_dcvs_ext[7])
        : snprintf(buf, sizeof(buf),
            "lvl=%d mhz=%d busy=%d%% active_floor=%d eff_top=%d temp=%d.%dC early_wakes=%d therm_caps=%d",
            native_gpu_dcvs_ext[0], native_gpu_dcvs_ext[1], native_gpu_dcvs_ext[2],
            native_gpu_dcvs_ext[3], native_gpu_dcvs_ext[4], mc / 1000, (mc < 0 ? -mc : mc) % 1000 / 100,
            native_gpu_dcvs_ext[6], native_gpu_dcvs_ext[7]);
    if (n <= 0) return ENOTSUP;
    const size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, len + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, unixnu_gpu_dcvs,
            CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
            NULL, 0, uke_gpu_dcvs_sysctl, "A",
            "SM7675 Adreno 732 GPU DCVS & scheduler live diagnostics");

static int uke_cpu_sched_sysctl SYSCTL_HANDLER_ARGS {
#pragma unused(oidp, arg1, arg2)
    char buf[256];
    const int n = snprintf(buf, sizeof(buf),
        "d0=%uMHz d1=%uMHz d2=%uMHz l3=%u/%uMHz mem_tier=%u rec_mask=0x%02x rec_chg=%u",
        native_cpufreq_sched_ext[0], native_cpufreq_sched_ext[1], native_cpufreq_sched_ext[2],
        native_cpufreq_sched_ext[3], native_cpufreq_sched_ext[4],
        native_cpufreq_sched_ext[5], native_cpufreq_sched_ext[6], native_cpufreq_sched_ext[7]);
    if (n <= 0) return ENOTSUP;
    const size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
    return SYSCTL_OUT(req, buf, len + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, unixnu_cpu_sched,
            CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
            NULL, 0, uke_cpu_sched_sysctl, "A",
            "SM7675 big.LITTLE AMP scheduler, dynamic L3 and memory BCM live diagnostics");

void uke_dpu9_sysctl_anchor(void) {}
