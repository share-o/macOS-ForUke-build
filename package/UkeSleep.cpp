// SPDX-License-Identifier: BSD-2-Clause-Patent
// ArmCpu board adaptation of sheng's sleep controller for Uke's PMIC PON.
#include <IOKit/IOLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/pwr_mgt/IOPMPrivate.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "ArmCpuSleep.h"

extern "C" int armcpu_sleep_register(const struct armcpu_sleep_board *);
extern "C" int armcpu_sleep_register_poll(const struct armcpu_sleep_poll *);
extern "C" volatile struct armcpu_sleep_stats armcpu_sleep_stats;
extern "C" uint32_t uke_buttons_sleep_intid(void);
extern "C" bool uke_buttons_sleep_armed(void);
extern "C" bool uke_buttons_sleep_check(void);
extern "C" void uke_buttons_resume(void);
extern "C" void uke_gunyah_wdt_sleep_tick(void);
extern "C" void uke_sleep_backlight(unsigned message);
extern "C" void uke_backlight_power_blank(void) __attribute__((weak_import));
extern "C" void uke_backlight_power_unblank(void) __attribute__((weak_import));
extern "C" void uke_backlight_lid(bool closed) __attribute__((weak_import));
extern "C" void uke_sleep_keyboard(unsigned message) __attribute__((weak_import));
extern "C" bool uke_keyboard_lid_closed(void) __attribute__((weak_import));
extern "C" bool uke_keyboard_lid_opened(void) __attribute__((weak_import));
extern "C" void uke_wifi_ahb_wake(void);
extern "C" void uke_wifi_sleep_resume(void);
extern "C" void uke_wifi_wpss_resume(void);
extern "C" void uke_wifi_net_sleep(void);
extern "C" void uke_wifi_net_resume(void);
extern "C" volatile int uke_shutdown_howto __attribute__((weak_import));

namespace {
bool gStarted, gRegistered, gPsciStarted, gHaltEntered, gShutdownFallbackArmed;
bool gPowerWake, gLidWake, gSleepActive, gPowerSleepRequested, gPowerCancelWake;
bool gPsciHasOff, gPsciHasReset, gPsciHasReset2_32, gPsciHasReset2_64;
unsigned int gShutdownFallbackType;
uint32_t gWakeIntid;
constexpr uint32_t kLidPollMs = 200;
constexpr uint32_t kPsciFeatures = 0x8400000au;
constexpr uint32_t kPsciSystemOff = 0x84000008u;
constexpr uint32_t kPsciSystemReset = 0x84000009u;
constexpr uint32_t kPsciSystemReset2_32 = 0x84000012u;
constexpr uint32_t kPsciSystemReset2_64 = 0xc4000012u;

uint64_t psciSmc(uint64_t fid, uint64_t a1) {
    register uint64_t x0 __asm__("x0") = fid;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile("smc #0"
        : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
        :
        : "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
          "x12", "x13", "x14", "x15", "x16", "x17");
    return x0;
}

int ukeHaltRestart(unsigned int type) {
    if (type == kPEHaltCPU || type == kPEUPSDelayHaltCPU) {
        if (!gPsciHasOff) return -1;
        if (__atomic_exchange_n(&gHaltEntered, true, __ATOMIC_ACQ_REL)) {
            for (;;) __asm__ volatile("wfe" ::: "memory");
        }
        printf("UKE POWER: halt via PSCI SYSTEM_OFF\n");
        __asm__ volatile("msr daifset, #0xf\n\tdsb sy\n\tisb" ::: "memory");
        const int32_t rc = static_cast<int32_t>(psciSmc(kPsciSystemOff, 0));
        printf("UKE POWER: PSCI SYSTEM_OFF returned %d\n", rc);
        for (;;) __asm__ volatile("wfe" ::: "memory");
    }
    if (type == kPERestartCPU) {
        if (!gPsciHasReset && !gPsciHasReset2_32 && !gPsciHasReset2_64) return -1;
        if (__atomic_exchange_n(&gHaltEntered, true, __ATOMIC_ACQ_REL)) {
            for (;;) __asm__ volatile("wfe" ::: "memory");
        }
        printf("UKE POWER: restart via PSCI SYSTEM_RESET\n");
        __asm__ volatile("msr daifset, #0xf\n\tdsb sy\n\tisb" ::: "memory");
        int32_t rc = -1;
        if (gPsciHasReset) {
            rc = static_cast<int32_t>(psciSmc(kPsciSystemReset, 0));
            printf("UKE POWER: PSCI SYSTEM_RESET returned %d\n", rc);
        }
        if (gPsciHasReset2_32) {
            rc = static_cast<int32_t>(psciSmc(kPsciSystemReset2_32, 0));
            printf("UKE POWER: PSCI SYSTEM_RESET2_32 returned %d\n", rc);
        }
        if (gPsciHasReset2_64) {
            rc = static_cast<int32_t>(psciSmc(kPsciSystemReset2_64, 0));
            printf("UKE POWER: PSCI SYSTEM_RESET2_64 returned %d\n", rc);
        }
        for (;;) __asm__ volatile("wfe" ::: "memory");
    }
    return -1;
}

void shutdownFallbackThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "uke shutdown watchdog");
    for (unsigned elapsed = 0; elapsed < 10000; elapsed += 250) {
        IOSleep(250);
        if (__atomic_load_n(&gHaltEntered, __ATOMIC_ACQUIRE)) return;
    }
    if (!__atomic_load_n(&gHaltEntered, __ATOMIC_ACQUIRE)) {
        const unsigned int type = __atomic_load_n(&gShutdownFallbackType, __ATOMIC_ACQUIRE);
        printf("UKE POWER: reboot(2) stalled >10s after PagingOff, forcing PSCI haltRestart(%u)\n", type);
        ukeHaltRestart(type);
    }
}

void registerPsciHaltRestart() {
    if (__atomic_exchange_n(&gPsciStarted, true, __ATOMIC_ACQ_REL)) return;
    gPsciHasOff = static_cast<int32_t>(psciSmc(kPsciFeatures, kPsciSystemOff)) >= 0;
    gPsciHasReset = static_cast<int32_t>(psciSmc(kPsciFeatures, kPsciSystemReset)) >= 0;
    gPsciHasReset2_32 = static_cast<int32_t>(psciSmc(kPsciFeatures, kPsciSystemReset2_32)) >= 0;
    gPsciHasReset2_64 = static_cast<int32_t>(psciSmc(kPsciFeatures, kPsciSystemReset2_64)) >= 0;
    if (!gPsciHasOff && !gPsciHasReset && !gPsciHasReset2_32 && !gPsciHasReset2_64) {
        IOLog("UKE POWER: PSCI off/reset unavailable\n");
        return;
    }
    int (*expected)(unsigned int) = nullptr;
    const bool owned = __atomic_compare_exchange_n(
        &PE_halt_restart, &expected, ukeHaltRestart, false,
        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    IOLog("UKE POWER: PE_halt_restart %s (off=%u reset=%u reset2=%u/%u)\n",
          owned ? "registered" : "already owned", gPsciHasOff, gPsciHasReset,
          gPsciHasReset2_32, gPsciHasReset2_64);
}

// These three ArmCpu callbacks execute without normal driver scheduling.
void prepare() {
    __atomic_store_n(&gPowerWake, false, __ATOMIC_RELAXED);
    __atomic_store_n(&gLidWake, false, __ATOMIC_RELAXED);
}

int shouldWake(uint32_t intid) {
    if (intid != gWakeIntid || !uke_buttons_sleep_check()) return 0;
    __atomic_store_n(&gPowerWake, true, __ATOMIC_RELEASE);
    return 1;
}

uint32_t lidPollInterval() {
    if (__atomic_load_n(&gPowerCancelWake, __ATOMIC_ACQUIRE)) return 10;
    return uke_keyboard_lid_closed && uke_keyboard_lid_closed() ? kLidPollMs : 0;
}

int checkLid() {
    if (__atomic_exchange_n(&gPowerCancelWake, false, __ATOMIC_ACQ_REL)) {
        __atomic_store_n(&gPowerWake, true, __ATOMIC_RELEASE);
        return 1;
    }
    if (!uke_keyboard_lid_opened || !uke_keyboard_lid_opened()) return 0;
    __atomic_store_n(&gLidWake, true, __ATOMIC_RELEASE);
    return 1;
}

const struct armcpu_sleep_poll kLidPoll = {lidPollInterval, checkLid};
const struct armcpu_sleep_board kBoard = {
    prepare, shouldWake, nullptr, &gWakeIntid, 1, uke_gunyah_wdt_sleep_tick, 10
};
static_assert(sizeof(kBoard) == ARMCPU_SLEEP_BOARD_SIZE);
static_assert(sizeof(armcpu_sleep_stats) == ARMCPU_SLEEP_STATS_SIZE);

IOReturn capabilityChange(void *, void *, UInt32 message, IOService *, void *messageArgument, vm_size_t) {
    if (message == kIOMessageSystemPagingOff ||
        message == kIOMessageSystemWillPowerOff ||
        message == kIOMessageSystemWillRestart) {
        if (message == kIOMessageSystemWillPowerOff) {
            __atomic_store_n(&gShutdownFallbackType, kPEHaltCPU, __ATOMIC_RELEASE);
        } else if (message == kIOMessageSystemWillRestart) {
            __atomic_store_n(&gShutdownFallbackType, kPERestartCPU, __ATOMIC_RELEASE);
        } else if (!__atomic_load_n(&gShutdownFallbackArmed, __ATOMIC_ACQUIRE)) {
            // RB_HALT == 0x08 in <sys/reboot.h>
            const bool isHalt = (&uke_shutdown_howto != nullptr) && ((uke_shutdown_howto & 0x8) != 0);
            __atomic_store_n(&gShutdownFallbackType, isHalt ? kPEHaltCPU : kPERestartCPU, __ATOMIC_RELEASE);
        }
        if (!__atomic_exchange_n(&gShutdownFallbackArmed, true, __ATOMIC_ACQ_REL)) {
            thread_t t;
            if (kernel_thread_start(shutdownFallbackThread, nullptr, &t) == KERN_SUCCESS)
                thread_deallocate(t);
        }
        return kIOReturnSuccess;
    }
    if (message != kIOMessageSystemCapabilityChange || !messageArgument) return kIOReturnSuccess;
    auto *p = static_cast<IOPMSystemCapabilityChangeParameters *>(messageArgument);
    const bool fromCpu = (p->fromCapabilities & kIOPMSystemCapabilityCPU) != 0;
    const bool toCpu = (p->toCapabilities & kIOPMSystemCapabilityCPU) != 0;
    if ((p->changeFlags & kIOPMSystemCapabilityWillChange) && fromCpu && !toCpu) {
        IOLog("UKE SLEEP: cap %x->%x stopping Wi-Fi radio for deep sleep\n",
              p->fromCapabilities, p->toCapabilities);
        uke_wifi_net_sleep();
    }
    return kIOReturnSuccess;
}

IOReturn sleepWake(void *, void *, UInt32 message, IOService *, void *, vm_size_t) {
    if (uke_sleep_keyboard) uke_sleep_keyboard(message);
    switch (message) {
    case kIOMessageSystemWillSleep:
        __atomic_store_n(&gSleepActive, true, __ATOMIC_RELEASE);
        __atomic_store_n(&gPowerSleepRequested, false, __ATOMIC_RELEASE);
        IOLog("UKE SLEEP: will sleep power_key_armed=%u lid_poll_ms=%u\n", uke_buttons_sleep_armed(), lidPollInterval());
        uke_sleep_backlight(message);
        break;
    case kIOMessageSystemWillNotSleep:
        __atomic_store_n(&gSleepActive, false, __ATOMIC_RELEASE);
        __atomic_store_n(&gPowerSleepRequested, false, __ATOMIC_RELEASE);
        __atomic_store_n(&gPowerCancelWake, false, __ATOMIC_RELEASE);
        uke_sleep_backlight(message);
        uke_wifi_net_resume();
        break;
    case kIOMessageSystemWillPowerOn: {
        IOPMrootDomain *root = IOService::getPMRootDomain();
        if (root && __atomic_load_n(&gPowerWake, __ATOMIC_ACQUIRE))
            root->claimSystemWakeEvent(root, kIOPMWakeEventSource, "Uke power key");
        if (__atomic_load_n(&gLidWake, __ATOMIC_ACQUIRE)) {
            if (uke_backlight_lid) uke_backlight_lid(false);
            if (root) {
                root->receivePowerNotification(kIOPMClamshellOpened);
                root->claimSystemWakeEvent(root, kIOPMWakeEventSource, "Uke cover opened");
            }
        }
        uke_sleep_backlight(message);
        break;
    }
    case kIOMessageSystemHasPoweredOn: {
        __atomic_store_n(&gSleepActive, false, __ATOMIC_RELEASE);
        __atomic_store_n(&gPowerSleepRequested, false, __ATOMIC_RELEASE);
        __atomic_store_n(&gPowerCancelWake, false, __ATOMIC_RELEASE);
        const auto &stats = armcpu_sleep_stats;
        uint64_t rate;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(rate));
        const uint64_t durationMs = rate ? stats.asleep_ticks * 1000 / rate : 0;
        const bool powerWake = __atomic_exchange_n(&gPowerWake, false, __ATOMIC_ACQ_REL);
        const bool lidWake = __atomic_exchange_n(&gLidWake, false, __ATOMIC_ACQ_REL);
        IOLog("UKE SLEEP: resumed power=%u lid=%u reason=%u intid=%u ms=%llu entries=%u ticks=%u spurious=%u masked=%u unarmed=%u cpu_off_failures=%u phase=%u\n",
              powerWake, lidWake, stats.last_reason, stats.last_intid,
              durationMs, stats.entries, stats.ticks, stats.spurious, stats.masked, stats.unarmed,
              stats.cpu_off_failures, stats.phase);
        uke_sleep_backlight(message);
        if (powerWake) uke_buttons_resume();
        uke_wifi_sleep_resume();
        uke_wifi_wpss_resume();
        uke_wifi_ahb_wake();
        uke_wifi_net_resume();
        break;
    }
    default:
        break;
    }
    return kIOReturnSuccess;
}

void install(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "uke sleep");
    IONotifier *interest = nullptr;
    IONotifier *priorityInterest = nullptr;
    int result = kIOReturnNotReady;
    for (unsigned attempt = 0; attempt < 240; ++attempt) {
        if (uke_buttons_sleep_armed() && IOService::getPMRootDomain()) {
            if (!interest) interest = registerSleepWakeInterest(sleepWake, nullptr, nullptr);
            if (!priorityInterest) priorityInterest = registerPrioritySleepWakeInterest(capabilityChange, nullptr, nullptr);
            if (interest && priorityInterest) {
                result = armcpu_sleep_register(&kBoard);
                if (!result) {
                    const int pollResult = armcpu_sleep_register_poll(&kLidPoll);
                    __atomic_store_n(&gRegistered, true, __ATOMIC_RELEASE);
                    IOLog("UKE SLEEP: wake source ready power_intid=%u lid_poll_rc=%d\n", gWakeIntid, pollResult);
                    return;
                }
            }
        }
        IOSleep(250);
    }
    if (priorityInterest) priorityInterest->remove();
    if (interest) interest->remove();
    IOLog("UKE SLEEP: wake source unavailable rc=0x%x power_key_armed=%u\n",
          result, uke_buttons_sleep_armed());
}
} // namespace

extern "C" bool uke_platform_sleep_ready(void) {
    return __atomic_load_n(&gRegistered, __ATOMIC_ACQUIRE) && uke_buttons_sleep_armed();
}

extern "C" bool uke_sleep_power_is_blanked(void) {
    return __atomic_load_n(&gPowerSleepRequested, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&gSleepActive, __ATOMIC_ACQUIRE);
}

extern "C" void uke_sleep_cancel_power_button(void) {
    __atomic_store_n(&gPowerSleepRequested, false, __ATOMIC_RELEASE);
    __atomic_store_n(&gPowerCancelWake, true, __ATOMIC_RELEASE);
    if (uke_backlight_power_unblank) uke_backlight_power_unblank();
    if (IOPMrootDomain *root = IOService::getPMRootDomain()) {
        root->requestUserActive(root, "Uke power key");
        root->claimSystemWakeEvent(root, kIOPMWakeEventSource, "Uke power key");
    }
    IOLog("UKE SLEEP: power button cancel/wake requested\n");
}

extern "C" void uke_sleep_request_power_button(void) {
    if (!uke_platform_sleep_ready()) return;
    if (__atomic_load_n(&gSleepActive, __ATOMIC_ACQUIRE)) return;
    if (__atomic_exchange_n(&gPowerSleepRequested, true, __ATOMIC_ACQ_REL)) return;
    __atomic_store_n(&gPowerCancelWake, false, __ATOMIC_RELEASE);
    if (uke_backlight_power_blank) uke_backlight_power_blank();
    if (IOPMrootDomain *root = IOService::getPMRootDomain()) {
        const IOReturn rc = root->receivePowerNotification(kIOPMSleepNow);
        IOLog("UKE SLEEP: power button sleep requested rc=0x%x\n", (unsigned)rc);
        if (rc != kIOReturnSuccess) {
            __atomic_store_n(&gPowerSleepRequested, false, __ATOMIC_RELEASE);
            uke_sleep_backlight(kIOMessageSystemWillNotSleep);
        }
    } else {
        __atomic_store_n(&gPowerSleepRequested, false, __ATOMIC_RELEASE);
    }
}

extern "C" void uke_sleep_probe(void) {
    registerPsciHaltRestart();
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("platform-sleep", &enabled, sizeof(enabled)) || enabled != 1 ||
        __atomic_exchange_n(&gStarted, true, __ATOMIC_ACQ_REL)) return;
    gWakeIntid = uke_buttons_sleep_intid();
    thread_t thread;
    const kern_return_t result = kernel_thread_start(install, nullptr, &thread);
    if (result == KERN_SUCCESS) thread_deallocate(thread);
    else IOLog("UKE SLEEP: registration thread failed rc=0x%x\n", result);
}
