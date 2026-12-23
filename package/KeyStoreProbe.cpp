// SPDX-License-Identifier: BSD-2-Clause-Patent
// Mutually exclusive offline probes: unchanged target keystore loading, or
// ephemeral notification-only service. Neither supplies keys or unlock state.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSKext.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSSymbol.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
extern kmod_info_t g_kernel_kmod_info;
extern "C" void native_keyevents_static_init(void) __asm__("__GLOBAL__sub_I_NativeKeyStoreEvents.cpp");
extern "C" IOService *native_keyevents_allocate(void);
extern "C" {
volatile uint32_t native_keyevents_stage, native_keyevents_refused_opens;
volatile int native_keyevents_status = -1;
volatile uint64_t native_keyevents_service;
void native_keyevents_open_refused(void) {
    native_keyevents_refused_opens = native_keyevents_refused_opens + 1;
}
// aks=1: the owned AppleKeyStore answers the state queries (no passcode, nothing locked); counters feed the diagnostic
// page's extension rows (slots 0-1): opens/calls, then selector:count per selector seen ('e' = the last answer was an error).
extern char boot_progress_ext[8][48];
volatile uint32_t native_aks_opens, native_aks_calls;
static volatile uint32_t aks_count[96];
static volatile int32_t aks_rc[96];
bool native_aks_state_enabled(void) {
    static int cached = -1;
    if (cached < 0) {
        unsigned value = 0;
        cached = PE_parse_boot_argn("aks", &value, sizeof(value)) && value == 1;
    }
    return cached == 1;
}
// aks-sls=<n> overrides the reported lock state (default 0 = unlocked; 3 = MobileKeyBag's "no passcode").
uint32_t native_aks_lock_state(void) {
    static int cached = -1;
    if (cached < 0) {
        unsigned value = 0;
        if (!PE_parse_boot_argn("aks-sls", &value, sizeof(value)) || value > 7) value = 0;
        cached = (int)value;
    }
    return (uint32_t)cached;
}
static void aks_publish(void) {
    // Slot 0: counters; slot 1: selector:count tokens ('e' = the last answer was an error). Slots 2-3 belong to the Data store.
    char row[48];
    unsigned used = 0;
    row[0] = 0;
    for (unsigned sel = 0; sel < 96; ++sel) {
        if (!aks_count[sel]) continue;
        char token[16];
        int n = snprintf(token, sizeof token, "%u:%u%s ", sel, aks_count[sel], aks_rc[sel] ? "e" : "");
        if (n <= 0 || used + (unsigned)n > 46) break;
        memcpy(row + used, token, (size_t)n + 1);
        used += (unsigned)n;
    }
    char head[48];
    snprintf(head, sizeof head, "AKS opens=%u calls=%u", native_aks_opens, native_aks_calls);
    for (unsigned i = 0; i < 47; ++i) boot_progress_ext[0][i] = head[i] ? head[i] : ' ';
    boot_progress_ext[0][47] = 0;
    unsigned i = 0;
    for (; i < 47 && row[i]; ++i) boot_progress_ext[1][i] = row[i];
    for (; i < 47; ++i) boot_progress_ext[1][i] = ' ';
    boot_progress_ext[1][47] = 0;
}
// The identity that keys software wrapping. Zero when the platform has none, which fails wrapping.
size_t native_aks_device_id(uint8_t *out, size_t capacity) {
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    OSData *id = chosen ? OSDynamicCast(OSData, chosen->getProperty("unique-chip-id")) : nullptr;
    size_t n = 0;
    if (id && id->getLength() >= 8 && id->getLength() <= capacity) {
        const uint8_t *bytes = static_cast<const uint8_t *>(id->getBytesNoCopy());
        bool nonzero = false;
        for (unsigned i = 0; i < id->getLength(); ++i) { out[i] = bytes[i]; nonzero |= bytes[i] != 0; }
        if (nonzero) n = id->getLength();
    }
    if (chosen) chosen->release();
    return n;
}
void native_aks_opened(void) {
    native_aks_opens = native_aks_opens + 1;
    aks_publish();
}
extern "C" void minimal_sep_aks_audit_kernel(uint32_t aksSelector, int32_t aksRc) __attribute__((weak_import));
struct MinimalSepAcmBridgeOpsCompat {
    int32_t (*isReady)(void *ctx);
    int32_t (*copyPassphrase)(void *ctx, const uint8_t handle[16], uint8_t *outPass, size_t outCap, size_t *outLen);
    int32_t (*attachVerifiedPassphrase)(void *ctx, const uint8_t handle[16], const uint8_t *pass, size_t passLen);
};
extern "C" void minimal_sep_register_acm_bridge_kernel(const MinimalSepAcmBridgeOpsCompat *ops, void *ctx) __attribute__((weak_import));
struct MinimalSepKeybagStateCompat {
    int32_t  handle;
    uint32_t configured;
    uint32_t unlocked;
    uint32_t failedCount;
    uint32_t backoffSec;
};
extern "C" int32_t minimal_sep_query_keybag_state_kernel(int32_t handle,
                                                         MinimalSepKeybagStateCompat *outState) __attribute__((weak_import));
extern "C" int32_t minimal_sep_verify_aks_password_kernel(int32_t handle,
                                                          uint32_t aksLockState,
                                                          uint32_t isAcm,
                                                          const uint8_t *rawIn,
                                                          size_t rawLen) __attribute__((weak_import));
extern "C" int32_t minimal_acm_is_ready_kernel(void) __attribute__((weak_import));
extern "C" int32_t minimal_acm_copy_passphrase_kernel(const uint8_t handle[16], uint8_t *outPass, size_t outCap, size_t *outLen) __attribute__((weak_import));
extern "C" int32_t minimal_acm_attach_verified_passphrase_kernel(const uint8_t handle[16], const uint8_t *pass, size_t passLen) __attribute__((weak_import));

static int32_t uke_acm_bridge_is_ready(void *ctx) {
    (void)ctx;
    return (&minimal_acm_is_ready_kernel) ? minimal_acm_is_ready_kernel() : 0;
}
static int32_t uke_acm_bridge_copy(void *ctx, const uint8_t handle[16], uint8_t *outPass, size_t outCap, size_t *outLen) {
    (void)ctx;
    return (&minimal_acm_copy_passphrase_kernel) ? minimal_acm_copy_passphrase_kernel(handle, outPass, outCap, outLen) : -5;
}
static int32_t uke_acm_bridge_attach(void *ctx, const uint8_t handle[16], const uint8_t *pass, size_t passLen) {
    (void)ctx;
    return (&minimal_acm_attach_verified_passphrase_kernel) ? minimal_acm_attach_verified_passphrase_kernel(handle, pass, passLen) : -5;
}
static const MinimalSepAcmBridgeOpsCompat kUkeAcmBridgeOps = {
    uke_acm_bridge_is_ready,
    uke_acm_bridge_copy,
    uke_acm_bridge_attach
};

static void uke_ensure_sep_acm_bridge(void) {
    static volatile uint32_t registered = 0;
    if (registered == 0 && &minimal_sep_register_acm_bridge_kernel) {
        registered = 1;
        minimal_sep_register_acm_bridge_kernel(&kUkeAcmBridgeOps, nullptr);
    }
}

void native_aks_query_sep_state(int32_t handle, uint32_t *outFailedCount, uint32_t *outBackoffSec) {
    if (outFailedCount) *outFailedCount = 0;
    if (outBackoffSec) *outBackoffSec = 0;
    unsigned sepMode = 0;
    if (!PE_parse_boot_argn("sep", &sepMode, sizeof(sepMode)) || sepMode < 3) return;
    if (!&minimal_sep_query_keybag_state_kernel) return;
    MinimalSepKeybagStateCompat st{};
    int32_t rc = minimal_sep_query_keybag_state_kernel(handle, &st);
    if (rc != 0 || (handle == 0 && st.configured == 0)) {
        /* macOS device-state queries pass system handle 0 while local user passcode lives in keybag 3. */
        MinimalSepKeybagStateCompat st3{};
        if (minimal_sep_query_keybag_state_kernel(3, &st3) == 0 && st3.configured != 0) {
            st = st3;
            rc = 0;
        }
    }
    if (rc == 0) {
        if (outFailedCount) *outFailedCount = st.failedCount;
        if (outBackoffSec) *outBackoffSec = st.backoffSec;
    }
}

int32_t native_aks_verify_password(const uint64_t *scalars, uint32_t scalarCount,
                                   const void *structIn, size_t structInSize) {
    unsigned sepMode = 0;
    PE_parse_boot_argn("sep", &sepMode, sizeof(sepMode));

    const uint64_t s0 = (scalars && scalarCount > 0) ? scalars[0] : 0;
    const uint64_t s1 = (scalars && scalarCount > 1) ? scalars[1] : 0;
    const uint64_t s2 = (scalars && scalarCount > 2) ? scalars[2] : 0;
    const uint64_t s3 = (scalars && scalarCount > 3) ? scalars[3] : 0;
    const uint64_t s4 = (scalars && scalarCount > 4) ? scalars[4] : 0;

    static volatile uint32_t verifyLogs = 0;
    if (verifyLogs < 32) {
        verifyLogs = verifyLogs + 1;
        IOLog("UKE AKS: verify_password sep=%u scIn=%u h=%lld f=0x%llx ptr=0x%llx len=%llu acm=%llu stIn=%zu\n",
              sepMode, scalarCount, (long long)s0, (unsigned long long)s1,
              (unsigned long long)s2, (unsigned long long)s3, (unsigned long long)s4, structInSize);
    }

    if (sepMode < 3) {
        return (int32_t)kIOReturnUnsupported;
    }

    uke_ensure_sep_acm_bridge();

    uint8_t buf[512];
    size_t len = 0;
    if (structIn && structInSize > 0) {
        if (structInSize > sizeof(buf)) return (int32_t)kIOReturnBadArgument;
        memcpy(buf, structIn, structInSize);
        len = structInSize;
    } else if (scalarCount >= 4 && s2 != 0 && s3 > 0) {
        if (s3 > sizeof(buf)) return (int32_t)kIOReturnBadArgument;
        if (copyin(s2, buf, (size_t)s3) != 0) {
            return (int32_t)kIOReturnBadArgument;
        }
        len = (size_t)s3;
    }

    int32_t vrc = (&minimal_sep_verify_aks_password_kernel)
                      ? minimal_sep_verify_aks_password_kernel((int32_t)s0, native_aks_lock_state(),
                                                               (uint32_t)(s4 != 0),
                                                               len > 0 ? buf : nullptr, len)
                      : (int32_t)kIOReturnUnsupported;

    if (verifyLogs <= 32) {
        static const uint8_t kAcmMagic[8] = { 'U', 'K', 'E', 'A', 'C', 'M', 0x01u, 0x00u };
        uint32_t pCnt = 0, s0Len = 0, s1Len = 0;
        unsigned s0Acm = 0, s1Acm = 0, eq = 0;
        if (len >= 8) {
            memcpy(&pCnt, buf, 4);
            memcpy(&s0Len, buf + 4, 4);
            if (s0Len >= 16u && 8u + (size_t)s0Len <= len) {
                s0Acm = (memcmp(buf + 8u, kAcmMagic, sizeof(kAcmMagic)) == 0) ? 1u : 0u;
            }
            size_t s1Hdr = 8u + (((size_t)s0Len + 3u) & ~(size_t)3u);
            if (pCnt >= 2u && s0Len <= 256u && s1Hdr + 4u <= len) {
                memcpy(&s1Len, buf + s1Hdr, 4);
                if (s1Len >= 16u && s1Hdr + 4u + (size_t)s1Len <= len) {
                    s1Acm = (memcmp(buf + s1Hdr + 4u, kAcmMagic, sizeof(kAcmMagic)) == 0) ? 1u : 0u;
                    if (s0Len == s1Len && s0Len == 16u && 8u + 16u <= len) {
                        eq = (memcmp(buf + 8u, buf + s1Hdr + 4u, 16u) == 0) ? 1u : 0u;
                    }
                }
            }
        }
        IOLog("UKE AKS: verify_password meta cnt=%u s0=%u(acm=%u) s1=%u(acm=%u) eq=%u rc=%d\n",
              pCnt, s0Len, s0Acm, s1Len, s1Acm, eq, vrc);
    }

    volatile uint8_t *vp = buf;
    for (size_t i = 0; i < sizeof(buf); ++i) vp[i] = 0;
    return vrc;
}

void native_aks_call(uint32_t selector, int32_t result) {
    native_aks_calls = native_aks_calls + 1;
    if (selector < 96) { aks_count[selector] = aks_count[selector] + 1; aks_rc[selector] = result; }
    if (result != 0) {
        static volatile uint32_t aks_err_logs = 0;
        if (aks_err_logs < 64) {
            aks_err_logs = aks_err_logs + 1;
            IOLog("UKE AKS: sel=%u (0x%x) rc=%d (0x%x) calls=%u\n",
                  selector, selector, result, (unsigned)result, (unsigned)native_aks_calls);
        }
        if (&minimal_sep_aks_audit_kernel) minimal_sep_aks_audit_kernel(selector, result);
    }
    aks_publish();
}
static void native_keyevents_probe(void) {
    unsigned enabled = 0, original = 0;
    if (!PE_parse_boot_argn("offline-key-events", &enabled, sizeof(enabled)) || enabled != 1 ||
        native_keyevents_stage) return;
    native_keyevents_stage = 1;
    PE_parse_boot_argn("offline-keystore", &original, sizeof(original));
    native_keyevents_status = kIOReturnNotPermitted;
    // An explicit plane requires a path without a second plane prefix.
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    if (!chosen) { native_keyevents_status = kIOReturnNoDevice; return; }
    OSData *data = chosen ? OSDynamicCast(OSData, chosen->getProperty("ephemeral-storage")) : nullptr;
    uint32_t ephemeral = 0;
    if (data && data->getLength() == sizeof(ephemeral))
        memcpy(&ephemeral, data->getBytesNoCopy(), sizeof(ephemeral));
    OSSafeReleaseNULL(chosen);
    // A persistent Data store (no ephemeral-storage) still has no SEP: aks keeps the owned service for it.
    if ((ephemeral != 1 && !native_aks_state_enabled()) || original) return;
    const OSSymbol *name = OSSymbol::withCString("AppleKeyStore");
    bool absent = name && !OSMetaClass::getMetaClassWithName(name);
    OSSafeReleaseNULL(name);
    if (!absent) return;
    IOService *provider = IOService::getResourceService();
    if (!provider) return;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    native_keyevents_static_init();
    native_keyevents_status = OSMetaClass::postModLoad(handle);
    if (native_keyevents_status) return;
    native_keyevents_stage = 2;
    IOService *service = native_keyevents_allocate();
    bool initialized = service && service->init();
    bool attached = initialized && service->attach(provider);
    bool started = attached && service->start(provider);
    if (!started) {
        if (attached) service->detach(provider);
        OSSafeReleaseNULL(service);
        native_keyevents_status = kIOReturnError;
        return;
    }
    native_keyevents_service = (uintptr_t)service;
    native_keyevents_status = kIOReturnSuccess;
    native_keyevents_stage = 3;
}
volatile uint32_t native_keystore_stage;
volatile int native_keystore_load_status = -1;
volatile uint64_t native_keystore_service;
volatile uint32_t native_keystore_class_size;
__attribute__((noinline)) void native_keystore_checkpoint(void) {
    __asm__ volatile("" ::: "memory");
}
class AppleDiagnosticDataAccessReadOnly : public IOService {
    OSDeclareDefaultStructors(AppleDiagnosticDataAccessReadOnly)
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
        OSObject *source = chosen ? chosen->copyProperty("syscfg-v2-data") : nullptr;
        OSData *data = OSDynamicCast(OSData, source);
        static const uint8_t kFallbackSysCfg[24] = {
            0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
            0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
            0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff
        };
        if (data) {
            setProperty("AppleDiagnosticDataSysCfg", data);
        } else if (OSData *fallback = OSData::withBytes(kFallbackSysCfg, sizeof(kFallbackSysCfg))) {
            setProperty("AppleDiagnosticDataSysCfg", fallback);
            fallback->release();
        }
        OSSafeReleaseNULL(source);
        OSSafeReleaseNULL(chosen);
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(AppleDiagnosticDataAccessReadOnly, IOService)

static volatile uint32_t uke_syscfg_published = 0;
static void uke_publish_syscfg_readonly(void) {
    if (__atomic_exchange_n(&uke_syscfg_published, 1u, __ATOMIC_ACQ_REL)) return;
    IOService *provider = IOService::getResourceService();
    if (!provider) return;
    auto *svc = new AppleDiagnosticDataAccessReadOnly;
    if (!svc) return;
    if (!svc->init() || !svc->attach(provider) || !svc->start(provider)) {
        svc->detach(provider);
        svc->release();
        return;
    }
    IOLog("UKE SysCfg: published AppleDiagnosticDataAccessReadOnly\n");
}

void native_keystore_probe(void) {
    native_keyevents_probe();
    uke_publish_syscfg_readonly();
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("offline-keystore", &enabled, sizeof(enabled)) || enabled != 1 ||
        native_keystore_stage) return;
    native_keystore_stage = 1;
    native_keystore_load_status = OSKext::loadKextWithIdentifier(
        "com.apple.driver.AppleSEPKeyStore", true, false,
        kOSKextExcludeNone, kOSKextExcludeNone, nullptr);
    native_keystore_stage = 2;
    if (!native_keystore_load_status) {
        OSDictionary *matching = IOService::serviceMatching("AppleKeyStore");
        IOService *service = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
        native_keystore_service = (uintptr_t)service;
        if (service) native_keystore_class_size = service->getMetaClass()->getClassSize();
        OSSafeReleaseNULL(service);
        OSSafeReleaseNULL(matching);
    }
    native_keystore_stage = 3;
    native_keystore_checkpoint();
}
}
