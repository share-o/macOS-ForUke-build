#!/usr/bin/env python3
"""
uke-fix-chromium-4k: Generic 4 KB page-alignment fixer for Chromium / CEF / Electron
macOS arm64 apps running on 4 KB-page UniXNU kernels.

Replaces hardcoded 16 KB alignment assertions right before mprotect():
  tst x0, #0x3fff (0xf240341f) -> tst x0, #0xfff (0xf2402c1f)
  tst x1, #0x3fff (0xf240343f) -> tst x1, #0xfff (0xf2402c3f)
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys

P0_ORIG = struct.pack("<I", 0xF240341F)  # tst x0, #0x3fff
P0_NEW = struct.pack("<I", 0xF2402C1F)   # tst x0, #0xfff
P1_ORIG = struct.pack("<I", 0xF240343F)  # tst x1, #0x3fff
P1_NEW = struct.pack("<I", 0xF2402C3F)   # tst x1, #0xfff

CANDIDATE_NAMES = {
    "Chromium Embedded Framework",
    "Electron Framework",
    "Google Chrome Framework",
    "Microsoft Edge Framework",
    "Brave Browser Framework",
    "QQNT",
}


def backup_dir_for_user() -> str:
    sudo_user = os.environ.get("SUDO_USER")
    if sudo_user:
        home = os.path.expanduser(f"~{sudo_user}")
    else:
        home = os.path.expanduser("~")
    return os.path.join(home, ".uke4k-backups")


def backup_path_for(target_path: str) -> str:
    # Keep backups OUTSIDE .app/.framework bundles so codesign is never polluted.
    h = hashlib.sha256(os.path.abspath(target_path).encode("utf-8")).hexdigest()[:12]
    base = os.path.basename(target_path).replace(" ", "_")
    return os.path.join(backup_dir_for_user(), f"{base}.{h}.orig")


def find_targets(app_path: str):
    targets = []
    fw_dir = os.path.join(app_path, "Contents", "Frameworks")
    if not os.path.isdir(fw_dir):
        return targets
    for root, _, files in os.walk(fw_dir):
        for fn in files:
            if fn in CANDIDATE_NAMES or fn.endswith("Framework"):
                p = os.path.join(root, fn)
                if not os.path.islink(p) and os.path.isfile(p) and os.path.getsize(p) > 10 * 1024 * 1024:
                    targets.append(p)
    return sorted(targets)


def scan_pairs(data: bytes, p0: bytes, p1: bytes):
    hits = []
    pos = 0
    while True:
        i = data.find(p0, pos)
        if i < 0:
            break
        if (i & 3) == 0:
            j = data.find(p1, i + 4, i + 24)
            if j >= 0 and (j & 3) == 0:
                hits.append((i, j))
        pos = i + 4
    return hits


def patch_binary(path: str, dry_run: bool = False) -> bool:
    with open(path, "rb") as f:
        raw = f.read()
    hits = scan_pairs(raw, P0_ORIG, P1_ORIG)
    if not hits:
        already = scan_pairs(raw, P0_NEW, P1_NEW)
        if already:
            print(f"[OK] Already patched ({len(already)} site(s)): {path}")
        else:
            print(f"[SKIP] No 16KB mprotect assert pair found: {path}")
        return False

    for i, j in hits:
        print(f"[MATCH] {path}: 0x{i:x} & 0x{j:x} (#0x3fff -> #0xfff)")

    if dry_run:
        return False

    bak = backup_path_for(path)
    os.makedirs(os.path.dirname(bak), exist_ok=True)
    if not os.path.exists(bak):
        shutil.copy2(path, bak)
        print(f"[BACKUP] {bak}")

    buf = bytearray(raw)
    for i, j in hits:
        buf[i : i + 4] = P0_NEW
        buf[j : j + 4] = P1_NEW
    with open(path, "wb") as f:
        f.write(buf)
    print(f"[PATCHED] {len(hits)} site(s) in {path}")
    return True


def restore_binary(path: str) -> bool:
    bak = backup_path_for(path)
    if not os.path.exists(bak):
        print(f"[SKIP] No backup found: {bak}")
        return False
    shutil.copy2(bak, path)
    print(f"[RESTORED] {path} <- {bak}")
    return True


def resign_app(app_path: str):
    # Clear quarantine / provenance xattrs and apply clean deep ad-hoc signature
    # without --preserve-metadata=entitlements (which causes LaunchServices rejection).
    subprocess.run(["xattr", "-cr", app_path], check=False)
    r = subprocess.run(
        ["codesign", "--force", "--deep", "--sign", "-", app_path],
        capture_output=True,
        text=True,
    )
    if r.returncode != 0:
        print(f"[WARN] codesign failed for {app_path}: {r.stderr.strip()}", file=sys.stderr)
    else:
        print(f"[SIGNED] {app_path} (deep ad-hoc)")


def main():
    ap = argparse.ArgumentParser(description="Fix Chromium/CEF/Electron 16KB page assert on 4KB UniXNU.")
    ap.add_argument("app", help="Path to .app bundle, e.g. /Applications/NeteaseMusic.app")
    ap.add_argument("--dry-run", action="store_true", help="Scan and print matches without modifying files")
    ap.add_argument("--restore", action="store_true", help="Restore original binary from ~/.uke4k-backups/")
    args = ap.parse_args()

    app_path = args.app.rstrip("/")
    if not os.path.isdir(app_path):
        print(f"[ERR] App not found: {app_path}", file=sys.stderr)
        sys.exit(1)

    targets = find_targets(app_path)
    if not targets:
        print(f"[ERR] No Chromium/Electron framework binary found under {app_path}", file=sys.stderr)
        sys.exit(1)

    if args.restore:
        changed = any(restore_binary(t) for t in targets)
        print("[DONE] Restore complete." if changed else "[DONE] Nothing restored.")
        return

    changed = False
    for t in targets:
        if patch_binary(t, dry_run=args.dry_run):
            changed = True

    if changed and not args.dry_run:
        resign_app(app_path)
        print("[DONE] Patch + resign complete.")
    elif args.dry_run:
        print("[DONE] Dry-run complete.")
    else:
        print("[DONE] Nothing changed.")


if __name__ == "__main__":
    main()
