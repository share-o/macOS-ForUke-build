#!/usr/bin/env bash
# Prepare a lightweight ARM64 Linux Image + BusyBox initramfs for uke-vmm (<= 32 MiB RAM).
set -euo pipefail

OUT_DIR="${1:-/usr/local/share/uke-vmm/linux}"
MIRROR="${ALPINE_MIRROR:-https://mirrors.tuna.tsinghua.edu.cn/alpine}"
mkdir -p "$OUT_DIR"
cd "$OUT_DIR"

echo "=== [1/3] Fetching Alpine aarch64 vmlinuz-virt ==="
if [ ! -f vmlinuz-virt ]; then
  curl -fSL "$MIRROR/latest-stable/releases/aarch64/netboot/vmlinuz-virt" -o vmlinuz-virt
fi

echo "=== [2/3] Extracting uncompressed ARM64 Image ==="
python3 - << 'PY'
import gzip, struct, subprocess

data = open("vmlinuz-virt", "rb").read()
if data[:2] == b"\x1f\x8b":
    img = gzip.decompress(data)
elif b"zimg" in data[:64]:
    off, sz = struct.unpack_from("<II", data, 8)
    comp = data[24:32].split(b"\x00")[0].decode("ascii", "ignore")
    payload = data[off:off+sz]
    if comp == "gzip":
        img = gzip.decompress(payload)
    elif comp == "zstd":
        img = subprocess.check_output(["zstd", "-dc"], input=payload)
    else:
        raise SystemExit(f"Unsupported zboot compression: {comp}")
else:
    img = data

open("Image", "wb").write(img)
code0, code1, text_off, image_size, flags = struct.unpack_from("<IIQQQ", img[:64], 0)
magic = img[56:60]
print(f"Image ready: {len(img)} bytes, magic={magic}, image_size={image_size/1048576:.2f} MiB, flags=0x{flags:x}")
PY

echo "=== [3/3] Fetching busybox-static & building initramfs.cpio.gz ==="
if [ ! -f busybox.static ]; then
  APK_NAME=$(curl -fsSL "$MIRROR/latest-stable/main/aarch64/" \
    | grep -oE 'busybox-static-[0-9][^"]+\.apk' | head -n 1)
  echo "Downloading $APK_NAME ..."
  curl -fSL "$MIRROR/latest-stable/main/aarch64/$APK_NAME" -o busybox-static.apk
  tar -xzf busybox-static.apk bin/busybox.static
  mv bin/busybox.static ./busybox.static
  rm -rf bin busybox-static.apk
  chmod +x busybox.static
fi

rm -rf rootfs
mkdir -p rootfs/{bin,sbin,usr/bin,usr/sbin,proc,sys,dev,tmp,etc,root}
cp busybox.static rootfs/bin/busybox
chmod +x rootfs/bin/busybox

for cmd in sh ash ls cat echo pwd uname ps free mount umount mkdir rm cp mv grep sed awk vi dmesg id whoami hostname poweroff reboot halt; do
  ln -sf busybox "rootfs/bin/$cmd"
done

cat > rootfs/init << 'EOF'
#!/bin/busybox sh
/bin/busybox mount -t proc proc /proc
/bin/busybox mount -t sysfs sysfs /sys
/bin/busybox mount -t devtmpfs devtmpfs /dev 2>/dev/null || true
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
export HOME=/root
export PS1='linux-gunyah:\w# '
echo ""
echo "============================================"
echo "  Welcome to ARM64 Linux on Gunyah EL2!"
echo "  Host: macOS 27.3 on Xiaomi Pad 7 (SM7675)"
echo "  Type 'poweroff -f' or press Ctrl+] to exit"
echo "============================================"
echo ""
exec /bin/sh
EOF
chmod +x rootfs/init

(cd rootfs && find . -print0 | cpio --null -ov --format=newc 2>/dev/null | gzip -9 > ../initramfs.cpio.gz)
rm -rf rootfs
ls -lh "$OUT_DIR/Image" "$OUT_DIR/initramfs.cpio.gz"
echo "=== DONE! Run: /usr/local/bin/uke-vmm linux $OUT_DIR/Image --initrd $OUT_DIR/initramfs.cpio.gz ==="
