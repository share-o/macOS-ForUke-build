/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * uke-sep-tool.c — MinimalAppleSEP userland administration CLI for Xiaomi Pad 7 (uke).
 *
 * Commands:
 *   uke-sep-tool status              Query MinimalAppleSEP capabilities & keybag 3 state
 *   uke-sep-tool enroll [handle]     Enroll local secret (read from stdin or TTY without echo)
 *   uke-sep-tool verify [handle]     Verify a secret against keybag (default 3)
 *   uke-sep-tool lock   [handle]     Lock keybag (default 3)
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <termios.h>
#include <IOKit/IOKitLib.h>

#include "MinimalAppleSEPAbi.h"

static void secure_zero(void *p, size_t n) {
    volatile uint8_t *vp = (volatile uint8_t *)p;
    while (n--) *vp++ = 0;
}

static io_connect_t open_sep(void) {
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("MinimalAppleSEP"));
    if (!svc) {
        fprintf(stderr, "ERROR: MinimalAppleSEP service not found (is sep=1..3 enabled?)\n");
        return IO_OBJECT_NULL;
    }
    io_connect_t conn = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || !conn) {
        fprintf(stderr, "ERROR: IOServiceOpen(MinimalAppleSEP) failed: 0x%x\n", kr);
        return IO_OBJECT_NULL;
    }
    return conn;
}

static int read_secret_line(const char *prompt, uint8_t *buf, size_t cap, size_t *outLen) {
    *outLen = 0;
    struct termios oldt, newt;
    int is_tty = isatty(STDIN_FILENO);
    if (is_tty) {
        fprintf(stderr, "%s", prompt);
        fflush(stderr);
        if (tcgetattr(STDIN_FILENO, &oldt) == 0) {
            newt = oldt;
            newt.c_lflag &= ~(tcflag_t)ECHO;
            tcsetattr(STDIN_FILENO, TCSANOW, &newt);
        }
    }
    char line[256];
    char *r = fgets(line, sizeof(line), stdin);
    if (is_tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
        fprintf(stderr, "\n");
    }
    if (!r) {
        secure_zero(line, sizeof(line));
        return -1;
    }
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
    if (len == 0 || len > cap) {
        secure_zero(line, sizeof(line));
        return -1;
    }
    memcpy(buf, line, len);
    *outLen = len;
    secure_zero(line, sizeof(line));
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <status|enroll|verify|lock> [handle=3]\n", argv[0]);
        return 2;
    }
    const char *cmd = argv[1];
    int32_t handle = (argc >= 3) ? (int32_t)strtol(argv[2], NULL, 0) : kMinimalSepKeybagSession;

    io_connect_t conn = open_sep();
    if (!conn) return 1;

    int exit_rc = 0;
    if (strcmp(cmd, "status") == 0) {
        MinimalSepCapabilities caps;
        size_t outSz = sizeof(caps);
        kern_return_t kr = IOConnectCallStructMethod(conn, kMinimalSepSelGetCapabilities, NULL, 0, &caps, &outSz);
        if (kr != KERN_SUCCESS) {
            fprintf(stderr, "GetCapabilities failed: 0x%x\n", kr);
            exit_rc = 1;
        } else {
            printf("MinimalAppleSEP: abi=%u mode=%u backend=%u caps=0x%x\n",
                   caps.abiVersion, caps.mode, caps.backendKind, caps.capabilities);
        }
        MinimalSepKeybagState st;
        size_t stSz = sizeof(st);
        kr = IOConnectCallStructMethod(conn, kMinimalSepSelGetKeybagState, &handle, sizeof(handle), &st, &stSz);
        if (kr != KERN_SUCCESS) {
            fprintf(stderr, "GetKeybagState(h=%d) failed: 0x%x\n", handle, kr);
            exit_rc = 1;
        } else {
            printf("Keybag %d: configured=%u unlocked=%u failedCount=%u backoffSec=%u\n",
                   st.handle, st.configured, st.unlocked, st.failedCount, st.backoffSec);
        }
    } else if (strcmp(cmd, "enroll") == 0) {
        MinimalSepSecretReq req;
        memset(&req, 0, sizeof(req));
        req.handle = handle;
        size_t slen = 0;
        if (read_secret_line("Enter secret for keybag: ", req.secret, sizeof(req.secret), &slen) != 0) {
            fprintf(stderr, "ERROR: empty or too-long secret\n");
            exit_rc = 2;
        } else {
            req.secretLen = (uint32_t)slen;
            size_t outSz = 0;
            kern_return_t kr = IOConnectCallStructMethod(conn, kMinimalSepSelSetSecret, &req, sizeof(req), NULL, &outSz);
            if (kr == KERN_SUCCESS) {
                printf("ENROLLED keybag %d OK (strict Fail-Closed active)\n", handle);
            } else {
                fprintf(stderr, "SetSecret(h=%d) failed: %d (0x%x)\n", handle, kr, (unsigned)kr);
                exit_rc = 1;
            }
        }
        secure_zero(&req, sizeof(req));
    } else if (strcmp(cmd, "verify") == 0) {
        MinimalSepSecretReq req;
        memset(&req, 0, sizeof(req));
        req.handle = handle;
        size_t slen = 0;
        if (read_secret_line("Enter secret to verify: ", req.secret, sizeof(req.secret), &slen) != 0) {
            fprintf(stderr, "ERROR: empty or too-long secret\n");
            exit_rc = 2;
        } else {
            req.secretLen = (uint32_t)slen;
            MinimalSepVerifyResp resp;
            memset(&resp, 0, sizeof(resp));
            size_t outSz = sizeof(resp);
            kern_return_t kr = IOConnectCallStructMethod(conn, kMinimalSepSelVerifySecret, &req, sizeof(req), &resp, &outSz);
            printf("Verify(h=%d): kr=%d (0x%x) verified=%u failedCount=%u backoffSec=%u\n",
                   handle, kr, (unsigned)kr, resp.verified, resp.failedCount, resp.backoffSec);
            if (kr != KERN_SUCCESS || !resp.verified) exit_rc = 1;
        }
        secure_zero(&req, sizeof(req));
    } else if (strcmp(cmd, "lock") == 0) {
        size_t outSz = 0;
        kern_return_t kr = IOConnectCallStructMethod(conn, kMinimalSepSelLockKeybag, &handle, sizeof(handle), NULL, &outSz);
        if (kr == KERN_SUCCESS) {
            printf("LOCKED keybag %d OK\n", handle);
        } else {
            fprintf(stderr, "LockKeybag(h=%d) failed: %d (0x%x)\n", handle, kr, (unsigned)kr);
            exit_rc = 1;
        }
    } else {
        fprintf(stderr, "Unknown command: %s\n", cmd);
        exit_rc = 2;
    }

    IOServiceClose(conn);
    return exit_rc;
}
