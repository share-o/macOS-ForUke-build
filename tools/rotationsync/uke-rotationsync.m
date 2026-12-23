#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/IOKitLib.h>
#import <dlfcn.h>
#import <objc/message.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>
#import <unistd.h>

static int set_touch_rotation(uint32_t deg) {
    /* WindowServer binds this digitizer to the built-in display via displayUUID
     * and already applies CGDisplayRotation; keep kernel touch rotation at 0
     * to avoid double-rotating coordinates. */
    (void)deg;
    uint32_t hw_deg = 0;
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("NativeHidInput"), &it) != KERN_SUCCESS)
        return -1;
    int ok = 0;
    io_service_t svc;
    while ((svc = IOIteratorNext(it)) != 0) {
        CFTypeRef prop = IORegistryEntryCreateCFProperty(svc, CFSTR("uke-touch-rotation"), kCFAllocatorDefault, 0);
        if (prop) {
            CFRelease(prop);
            CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &hw_deg);
            if (num) {
                if (IORegistryEntrySetCFProperty(svc, CFSTR("uke-touch-rotation"), num) == KERN_SUCCESS) ok = 1;
                CFRelease(num);
            }
        }
        IOObjectRelease(svc);
    }
    IOObjectRelease(it);
    return ok ? 0 : -1;
}

static uint32_t get_display_rotation(void) {
    double r = CGDisplayRotation(CGMainDisplayID());
    int d = ((int)(r + 0.5)) % 360;
    if (d < 0) d += 360;
    if (d == 90 || d == 180 || d == 270) return (uint32_t)d;
    return 0;
}

static int set_display_rotation(uint32_t deg) {
    static void *mp = NULL;
    if (!mp) mp = dlopen("/System/Library/PrivateFrameworks/MonitorPanel.framework/MonitorPanel", RTLD_LAZY);
    if (!mp) return -1;
    @autoreleasepool {
        Class mgrCls = NSClassFromString(@"MPDisplayMgr");
        if (!mgrCls) return -2;
        id mgr = ((id (*)(id, SEL))objc_msgSend)((id)mgrCls, sel_registerName("alloc"));
        mgr = ((id (*)(id, SEL))objc_msgSend)(mgr, sel_registerName("init"));
        if (!mgr) return -3;
        CGDirectDisplayID did = CGMainDisplayID();
        id disp = ((id (*)(id, SEL, int))objc_msgSend)(mgr, sel_registerName("displayWithID:"), (int)did);
        if (!disp) return -4;
        ((void (*)(id, SEL, int))objc_msgSend)(disp, sel_registerName("setOrientation:"), (int)deg);
    }
    set_touch_rotation(deg);
    return 0;
}

static int read_orient_state(uint32_t *state_out, uint32_t *seq_out) {
    io_service_t res = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOResources"));
    if (!res) return -1;
    int ok = -1;
    CFTypeRef s = IORegistryEntryCreateCFProperty(res, CFSTR("UkeOrientState"), kCFAllocatorDefault, 0);
    CFTypeRef q = IORegistryEntryCreateCFProperty(res, CFSTR("UkeOrientSeq"), kCFAllocatorDefault, 0);
    if (s && CFGetTypeID(s) == CFNumberGetTypeID()) {
        int32_t sv = 0;
        CFNumberGetValue((CFNumberRef)s, kCFNumberSInt32Type, &sv);
        *state_out = (uint32_t)sv;
        ok = 0;
    }
    if (q && CFGetTypeID(q) == CFNumberGetTypeID()) {
        int32_t qv = 0;
        CFNumberGetValue((CFNumberRef)q, kCFNumberSInt32Type, &qv);
        *seq_out = (uint32_t)qv;
    }
    if (s) CFRelease(s);
    if (q) CFRelease(q);
    IOObjectRelease(res);
    return ok;
}

static int orient_to_deg(uint32_t ori) {
    /* Xiaomi Pad 7 (uke) verified mapping:
     *   3 (SNO_LANDSCAPE_LEFT, docked normal) -> 0
     *   4 (SNO_LANDSCAPE_RIGHT, upside-down landscape) -> 180
     *   1 (SNO_PORTRAIT) -> 90
     *   2 (SNO_UPSIDE_DOWN) -> 270
     *   0/5/6 (unknown/face-up/face-down) -> keep current
     */
    switch (ori) {
    case 3: return 0;
    case 4: return 180;
    case 1: return 90;
    case 2: return 270;
    default: return -1;
    }
}

static int g_pending_deg = -1;
static CFAbsoluteTime g_pending_since = 0;
static CFAbsoluteTime g_last_change = 0;
static uint32_t g_last_synced_rot = 999;

static void sync_touch_only(void) {
    uint32_t rot = get_display_rotation();
    if (rot != g_last_synced_rot) {
        if (set_touch_rotation(rot) == 0) g_last_synced_rot = rot;
    }
}

static void on_reconfig(CGDirectDisplayID display, CGDisplayChangeSummaryFlags flags, void *userInfo) {
    (void)display; (void)flags; (void)userInfo;
    sync_touch_only();
}

static void on_timer(CFRunLoopTimerRef timer, void *info) {
    (void)timer; (void)info;
    sync_touch_only();
    if (access("/var/run/uke-autorotate-lock", F_OK) == 0) return;

    uint32_t ori = 0, seq = 0;
    if (read_orient_state(&ori, &seq) != 0) return;
    int want = orient_to_deg(ori);
    if (want < 0) {
        g_pending_deg = -1;
        return;
    }
    uint32_t cur = get_display_rotation();
    if ((uint32_t)want == cur) {
        g_pending_deg = -1;
        return;
    }
    CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
    if (want != g_pending_deg) {
        g_pending_deg = want;
        g_pending_since = now;
        return;
    }
    if (now - g_pending_since >= 0.10 && now - g_last_change >= 0.6) {
        if (set_display_rotation((uint32_t)want) == 0) {
            g_last_change = now;
            g_last_synced_rot = (uint32_t)want;
            g_pending_deg = -1;
        }
    }
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "--rotate") == 0) {
        uint32_t deg = (uint32_t)atoi(argv[2]);
        int rc = set_display_rotation(deg);
        printf("display_rot=%u rc=%d\n", get_display_rotation(), rc);
        return rc == 0 ? 0 : 1;
    }
    if (argc >= 2 && strcmp(argv[1], "--status") == 0) {
        uint32_t ori = 0, seq = 0;
        read_orient_state(&ori, &seq);
        printf("display_rot=%u ori=%u seq=%u mapped=%d\n",
               get_display_rotation(), ori, seq, orient_to_deg(ori));
        return 0;
    }
    sync_touch_only();
    CGDisplayRegisterReconfigurationCallback(on_reconfig, NULL);
    CFRunLoopTimerRef t = CFRunLoopTimerCreate(kCFAllocatorDefault,
                                               CFAbsoluteTimeGetCurrent() + 0.1,
                                               0.1, 0, 0, on_timer, NULL);
    CFRunLoopAddTimer(CFRunLoopGetCurrent(), t, kCFRunLoopCommonModes);
    CFRunLoopRun();
    return 0;
}
