// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM7675 ADSP sensor_pd FastRPC reverse file service (fastrpcglink-apps-dsp).
// Bridges SensorsRpc.c onto AdspProbe's GLINK channel, apps_smmu bypass for
// compute_cb11 (SIDs 0x1004/0x1084/0x1044/0x1064, bank 4), cdsp_region arena
// (0x99900000, 8 MiB), and /private/var/root/uke-sensors.pack via sheng_fw_*.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include "AppsSmmuLock.h"
#include "SmmuBypass.h"

extern "C" {
#include "ShengAdsp.h"
#include "SensorsRpc.h"
#include "SensorsArena.h"
int sheng_fw_open(const char *path, void **handle, uint64_t *size);
int sheng_fw_read(void *handle, uint64_t offset, void *to, size_t length);
void sheng_fw_close(void *handle);
}

namespace {
constexpr uint64_t kArenaPa = 0x99900000ull; // cdsp_region@99900000 (20 MiB no-map reserved)
constexpr uint64_t kSmmuBase = 0x15000000ull;
constexpr uint64_t kSmmuSize = 0x100000ull;
constexpr const char *kPackPath = "/private/var/root/uke-sensors.pack";
constexpr uint16_t kSensorSids[4] = {0x1004u, 0x1084u, 0x1044u, 0x1064u};

IOLock *gLock = nullptr;
int gWakeToken = 0;
uint32_t gWakeGen = 0;
ShengAdspChannel *gChannel = nullptr;
IOMemoryMap *gArenaMap = nullptr;
uint8_t *gBounce = nullptr;
uint8_t *gShadow = nullptr;
void *gPackHandle = nullptr;
uint64_t gPackSize = 0;
SsrCore gCore;
volatile int gCoreReady = 0;
volatile int gEarlyLinkUp = 0;
char gLastTrace[128] = "";
char gSmmuDiag[128] = "none";

uint64_t opNowMs(void *)
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ull;
}

int opSend(void *, const uint8_t *message, uint32_t length)
{
    if (!gChannel) return -1;
    return sheng_adsp_send(gChannel, message, length);
}

void wakeWorker()
{
    if (!gLock) return;
    IOLockLock(gLock);
    ++gWakeGen;
    IOLockWakeup(gLock, &gWakeToken, false);
    IOLockUnlock(gLock);
}

void opWait(void *, uint32_t ms)
{
    if (!gLock) { IOSleep(ms ? ms : 1); return; }
    uint64_t deadline = 0;
    clock_interval_to_deadline(ms ? ms : 1, kMillisecondScale, &deadline);
    IOLockLock(gLock);
    const uint32_t seen = gWakeGen;
    if (seen == gWakeGen) {
        IOLockSleepDeadline(gLock, &gWakeToken, deadline, THREAD_UNINT);
    }
    IOLockUnlock(gLock);
}

void opTrace(void *, const char *line)
{
    if (!line) return;
    strlcpy(gLastTrace, line, sizeof(gLastTrace));
    IOLog("UKE SSR: %s\n", line);
}

void opPublish(void *)
{
    __asm__ volatile("dsb sy" ::: "memory");
}

uint32_t smmuRd(void *ctx, unsigned off)
{
    return *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(ctx) + off);
}

void smmuWr(void *ctx, unsigned off, uint32_t val)
{
    *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(ctx) + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

int opPrepare(void *)
{
    IODeviceMemory *mem = IODeviceMemory::withRange(kSmmuBase, kSmmuSize);
    IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    if (!map) {
        strlcpy(gSmmuDiag, "map_fail", sizeof(gSmmuDiag));
        return -12;
    }
    AppsSmmuLock guard;
    if (!guard.ready()) {
        map->release();
        strlcpy(gSmmuDiag, "lock_fail", sizeof(gSmmuDiag));
        return -16;
    }
    const smmu_io io = {reinterpret_cast<void *>(map->getVirtualAddress()), smmuRd, smmuWr};
    unsigned ok = 0;
    const char *firstErr = nullptr;
    for (unsigned i = 0; i < 4; ++i) {
        const smmu_plan p = smmu_plan_bypass(&io, kSensorSids[i], kArenaPa, SSR_ARENA_BYTES);
        const char *err = smmu_configure_bypass(&io, &p, kSensorSids[i]);
        if (err) {
            if (!firstErr) firstErr = err;
        } else {
            ++ok;
        }
    }
    map->release();
    snprintf(gSmmuDiag, sizeof(gSmmuDiag), "ok=%u/4%s%s", ok, firstErr ? " err=" : "", firstErr ? firstErr : "");
    IOLog("UKE SSR SMMU: %s\n", gSmmuDiag);
    return ok == 4 ? 0 : -5;
}

int opPackSize(void *, uint64_t *size)
{
    if (!size) return SsrPackError;
    if (!gPackHandle) {
        uint64_t sz = 0;
        const int rc = sheng_fw_open(kPackPath, &gPackHandle, &sz);
        if (rc != 0 || !gPackHandle) {
            gPackHandle = nullptr;
            return SsrPackNotYet;
        }
        gPackSize = sz;
    }
    *size = gPackSize;
    return SsrPackOk;
}

int opPackRead(void *, uint64_t offset, void *to, uint32_t length)
{
    if (!gPackHandle || !to || offset + length > gPackSize) return -1;
    return sheng_fw_read(gPackHandle, offset, to, length);
}

void *opAlloc(void *, uint32_t bytes)
{
    return bytes ? IOMallocData(bytes) : nullptr;
}

const SsrOps kOps = {
    nullptr,
    opNowMs,
    opSend,
    opWait,
    opTrace,
    opPublish,
    opPrepare,
    opPackSize,
    opPackRead,
    opAlloc,
    nullptr,
    nullptr,
};

void onLinkState(void *, int up)
{
    if (!__atomic_load_n(&gCoreReady, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&gEarlyLinkUp, up ? 1 : 0, __ATOMIC_RELEASE);
        return;
    }
    ssr_core_channel(&gCore, up);
    wakeWorker();
}

void onLinkReceive(void *, const uint8_t *data, uint32_t length)
{
    if (!__atomic_load_n(&gCoreReady, __ATOMIC_ACQUIRE)) return;
    ssr_core_receive(&gCore, data, length);
    wakeWorker();
}

void publishStatus()
{
    static int32_t sLastSt = -999, sLastErr = -999;
    static uint32_t sLastCalls = 0xffffffffu, sLastOpens = 0xffffffffu;
    const SsrStatus &st = gCore.status;
    if (st.stage == sLastSt && st.error == sLastErr &&
        (st.calls == sLastCalls || (st.calls > 4 && st.calls - sLastCalls < 8)) &&
        st.opens == sLastOpens)
        return;
    IOService *res = IOService::getResourceService();
    if (!res) return;
    sLastSt = st.stage;
    sLastErr = st.error;
    sLastCalls = st.calls;
    sLastOpens = st.opens;
    char buf[256];
    snprintf(buf, sizeof(buf),
             "st=%d err=%d att=%u calls=%u open=%u miss=%u rd=%u ref=%u unk=%u fr=%s smmu=(%s) note=%s",
             st.stage, st.error, st.attaches, st.calls, st.opens, st.missing, st.reads,
             st.refused, st.unknown, ssr_frame_name(st.frame), gSmmuDiag, st.note[0] ? st.note : "-");
    res->setProperty("UkeSsrStatus", buf);
    if (gLastTrace[0]) res->setProperty("UkeSsrTrace", gLastTrace);
}

void sensorRpcThread(void *, wait_result_t)
{
    // Wait briefly for ADSP GLINK + UFS/USB SMMU setup to settle.
    IOSleep(2500);

    IODeviceMemory *arenaMem = IODeviceMemory::withRange(kArenaPa, SSR_ARENA_BYTES);
    gArenaMap = arenaMem ? arenaMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (arenaMem) arenaMem->release();
    gBounce = static_cast<uint8_t *>(IOMallocData(SSR_BOUNCE));
    gShadow = static_cast<uint8_t *>(IOMallocData(SSR_SHADOW_BYTES));
    if (!gArenaMap || !gBounce || !gShadow) {
        if (IOService *res = IOService::getResourceService())
            res->setProperty("UkeSsrStatus", "alloc_fail");
        thread_terminate(current_thread());
        return;
    }

    SsrConfig cfg = {};
    cfg.arena = reinterpret_cast<uint8_t *>(gArenaMap->getVirtualAddress());
    cfg.arena_pa = kArenaPa;
    cfg.arena_size = SSR_ARENA_BYTES;
    cfg.bounce = gBounce;
    cfg.shadow = gShadow;
    cfg.process = 1001u;
    cfg.bank = SSR_CONTEXT_BANK;
    cfg.log = 1u;
    cfg.frame = SSR_FRAME_DEFAULT;
    cfg.no_ladder = 0u;
    cfg.deadline_ms = SSR_DEADLINE_MS;

    ssr_core_init(&gCore, &kOps, &cfg);
    __atomic_store_n(&gCoreReady, 1, __ATOMIC_RELEASE);
    // gChannel is already registered synchronously in uke_sensor_rpc_start() before ADSP boots;
    // replay link_up if ADSP opened the channel before ssr_core_init finished.
    if (__atomic_load_n(&gEarlyLinkUp, __ATOMIC_ACQUIRE)) ssr_core_channel(&gCore, 1);

    for (;;) {
        const int cont = ssr_core_step(&gCore);
        publishStatus();
        if (!cont) break;
    }
    publishStatus();
    thread_terminate(current_thread());
}
} // namespace

extern "C" void uke_sensor_rpc_start(void)
{
    unsigned disabled = 0;
    if (PE_parse_boot_argn("uke-sensors", &disabled, sizeof(disabled)) && disabled == 0) return;
    if (gLock) return;
    gLock = IOLockAlloc();
    if (!gLock) return;
    // Register fastrpcglink-apps-dsp synchronously before adspThread boots the ADSP,
    // so ADSP's initial QCOM_GLINK_OPEN is never missed as an unknown channel.
    static const ShengAdspClient client = {onLinkState, onLinkReceive};
    gChannel = sheng_adsp_channel(SSR_CHANNEL, SSR_INTENT_SIZE, SSR_INTENT_COUNT, 0, &client, nullptr);
    thread_t th = nullptr;
    if (kernel_thread_start(sensorRpcThread, nullptr, &th) == KERN_SUCCESS && th) {
        thread_deallocate(th);
    }
}
