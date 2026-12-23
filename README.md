# macOS-ForUke

**UniXNU format-2 device repository for Xiaomi Pad 7 / POCO Pad X1 (`uke`, Qualcomm SM7675 / Snapdragon 7+ Gen 3, Adreno 732, 8 GiB RAM) running macOS 27.3 (`26C5035r`, profile `macos-27.3-uke`) natively via UEFI.**

---

## Hardware-Verified Status (2026-12-20 · `exp16k-r11`)

| Area | Status | Hardware Evidence (`bt202i`–`bt316`, `exp16k-r1`–`r11`) |
| --- | --- | --- |
| **Native 16 KiB Kernel & 7.19 GiB RAM** | ✅ **Hardware-verified** | Native ARM64 **16 KiB** pages (`hw.pagesize=16384`, `TG0=2/TG1=1`, `T0SZ=T1SZ=17`) + 32 KiB kernel stacks (`kernel_stack_pages=2`) + dynamic memory reclaim (`hw.memsize=7,717,634,048` B / **7.19 GiB**, +2.44 GiB over 4.75 GiB) + official 8/8 macOS memory & encrypted UFS swap policy (`vm_compression_limit=163840` 2.5 GiB cap, `vm.swapin_iotier_boost=1` TIER0 demand swap-in priority, `macos-jetsam-swap-policy`) |
| **GPU, NativeMetal V2 & End-to-End UBWC 4.0** | ✅ **Hardware-verified** | Adreno 732 (`0x43030b00`) running **`UniXNU/NativeMetal@82c2454f + PR #81 + A732`** (Metal 3 Indirect ArgBuf, `>255 B` MTLB names, `gen<8` FP16 FTZ, VFX/Weather fixes) + **SM7675 DPU 9.x `UkeDpu9Backend` end-to-end UBWC 4.0 scanout** (`hw.unixnu_dpu_ubwc_scanout=2`, `MDSS_UBWC_DEC_HW_VERSION=0x40030001`, `errs=0`, 2-pipe unified `VIG0+VIG1` anti-flash) + **SM7675 3.2 MiB GPU LLCC** (`gpu-llcc=0` opt-out) + `GopFramebuffer#18` (`protectionBits()=0`) |
| **144 Hz VFP Display, 5-Tier HiDPI & Auto-Rotate** | ✅ **Hardware-verified** | 7-tier VFP dynamic refresh rate (`30/48/50/60/90/120/144 Hz`, zero-jitter pure VFP switching + `UkeAutoDfps`), 5-tier 2× HiDPI scaling, Display P3, kernel-native `15%–90%` backlight, real-time 3-axis accelerometer over QRTR + 4-way auto-rotation (`tools/rotationsync/uke-rotationsync.m`) |
| **Storage (UFSHCI 4.0 MCQ)** | ✅ **3.22 GB/s read** | Native 8-queue lock-free UFSHCI 4.0 MCQ engine (`drivers/ShengUfs/UfsMcq.h`, `gear=5/5 lanes=2/2 ver=0x400 mcq=1 wb=1/6144`) + `ShengUfs#21` 16 KiB `PAGE_SIZE` verification alignment: `SEQ 1M QD=24` read **3215.5 MB/s**, `QD=16` write **2845.7 MB/s**, 4K random read **80,298 IOPS** |
| **CPU / L3 / GPU Adaptive Scheduling** | ✅ **Hardware-verified** | SM7675 big.LITTLE AMP dynamic recommended cores (`sched_perfcontrol_update_recommended_cores`) + EPSS dynamic L3 scaling (`kern.unixnu_cpu_sched`) + Adreno 732 9-step DCVS (`500↔950 MHz`), 4/16 ms event wake & `tsens1` 90–95°C thermal cap (`kern.unixnu_gpu_dcvs`) |
| **Low-Latency Audio & Mic** | ✅ **Hardware-verified** | 4×FS19xx quad speakers (`LPAIF_VA` 4ch TDM) + WCD939x SoundWire built-in mic (`Transport: Built-in`, `48 kHz`), `UkeAudioProbe` low-latency tuning (`~30 ms`) |
| **Wi-Fi, AWDL (`awdl0`) & BT** | ✅ **Hardware-verified** | WCN6750 (`ath11k` AHB) with **WB-IS cached-coherent DMA** (`err=0`, 32 MiB SSH **18.3–21.9 MB/s**) + `awdl0` (`status: active`, `wifip2pd`/`sharingd` live, opt-out `awdl=0`) + `QcaBluetooth` (3 Mbaud continuous BT audio) |
| **Keyboard Cover & 120 Hz Trackpad** | ✅ **Hardware-verified** | `nanosic,803` / `WN8030` + stock QTEE `devauth` TA (`__UNIXNU_RO,__firmware`, zero 60 s disconnects) + `UkeMagicTrackpad` direct to native `AppleMultitouchDriver` (`120.0 Hz` VSync-aligned) |
| **Sleep, Clean Reboot & Shutdown** | ✅ **Hardware-verified** | True deep sleep (`CPU 1->0`), magnetic hall-sensor lid sleep/wake with zero artifacts, automatic Wi-Fi resume, clean reboot & unplugged power-off |
| **GUI Auth & SEP (`MinimalAppleACM` / `MinimalAppleSEP`)** | ✅ **Hardware-verified** | Fail-Closed `MinimalAppleACM` (`acm=3`, 300 s monotonic TTL) + `MinimalAppleSEP` (`sep=3`, read-only `QTEE + UFS RPMB backend=3`, `AppleKeyStore` `sel=17/31/35/42/142`) + `tools/sep/uke_sep_tool.c` & `com.uke.sep-sync.plist` |
| **Gunyah EL2 Virtualization (16K Host → 4K Linux)** | ✅ **Hardware-verified** | `UkeGunyahService` ABI v2 (`gunyah-probe=1`, `MEM_APPEND` up to 512 MiB RAM, up to 16 MiB `MEM_SHARE` DMA pool, multi-vCPU up to 4 cores, Gunyah Doorbell IRQ `0xc6008012`) + `tools/gunyah/uke-vmm.c`: boots 2-vCPU SMP ARM64 Alpine Linux 6.12 + `fastfetch` inside macOS Terminal with zero-leak teardown (`mask=0x0`) |

---

## 1. Post-Install Setup & Troubleshooting (必看配置与常见问题)

### 1.1 Changing Login Password / Fixing `AKS Code: 0xe00002c7` (修改密码失败解决)

On macOS 27.3, a freshly provisioned admin user (e.g. `unixnu`) has no SecureToken yet. When changing the password via **System Settings** or CLI `passwd`, `opendirectoryd` attempts to create the system's first SecureToken / LocalPolicy AKS verifier, which fails with `AKS Code: e00002c7 (kIOReturnUnsupported)` (`ODErrorCredentialsOperationFailed`).

**Fix (run once on the tablet):**

```sh
# Disable SecureToken auto-enrollment for the local user so OpenDirectory updates ShadowHash directly
sudo dscl . -append /Users/unixnu AuthenticationAuthority ";DisabledTags;SecureToken"
```

After running this command, both **System Settings → Change Password** and CLI `passwd` work normally.

### 1.2 Enabling `MinimalAppleACM` + `MinimalAppleSEP` & Password Auto-Sync (`acm=3 sep=3`)

If you boot with `acm=3 sep=3` (for GUI authorization prompts, Passwords app unlock, and `MinimalAppleSEP` keybag 3 verification), also install `uke-sep-tool` and `com.uke.sep-sync` so password changes automatically sync the `SALTED-SHA512-PBKDF2` verifier into `MinimalAppleSEP` within ~45 ms:

```sh
# Compile & ad-hoc sign on the tablet:
clang -O2 -Wall -Wextra \
  -Ipackage/minimal-applesep \
  -framework IOKit -framework CoreFoundation \
  tools/sep/uke_sep_tool.c -o /usr/local/bin/uke-sep-tool
sudo codesign -s - -f /usr/local/bin/uke-sep-tool

# Install auto-sync LaunchDaemon (watches /var/db/dslocal/nodes/Default/users)
sudo cp tools/sep/com.uke.sep-sync.plist /Library/LaunchDaemons/
sudo chown root:wheel /Library/LaunchDaemons/com.uke.sep-sync.plist
sudo chmod 644 /Library/LaunchDaemons/com.uke.sep-sync.plist
sudo launchctl bootstrap system /Library/LaunchDaemons/com.uke.sep-sync.plist

# Verify status
sudo /usr/local/bin/uke-sep-tool status
```

### 1.3 4-Way Auto-Rotation Daemon (`uke-rotationsync`)

```sh
clang -O2 -fobjc-arc -framework Foundation -framework IOKit -framework CoreGraphics \
  tools/rotationsync/uke-rotationsync.m -o /usr/local/bin/uke-rotationsync
sudo codesign -s - -f /usr/local/bin/uke-rotationsync
```

### 1.4 Running 4 KiB ARM64 Linux inside macOS via Gunyah EL2 (`uke-vmm`)

Boot with `gunyah-probe=1` (reserves a 64 MiB contiguous physical pool at early boot; override with `gunyah-pool-mb=<N>` or disable with `gunyah-pool-mb=0`):

```sh
# Compile uke-vmm on the tablet
clang -O2 -Wall -Wextra -pthread -framework IOKit -framework CoreFoundation \
  -Ipackage tools/gunyah/uke-vmm.c -o /usr/local/bin/uke-vmm
sudo codesign -s - -f /usr/local/bin/uke-vmm

# Self-test & boot 2-vCPU Alpine Linux
/usr/local/bin/uke-vmm info
/usr/local/bin/uke-vmm selftest
/usr/local/bin/uke-vmm linux /Users/Shared/linux/Image \
  --initrd /Users/Shared/linux/initramfs.cpio.gz \
  --mem-mb 64 --cpus 2
# Exit Linux: run `poweroff -f` or press Ctrl-A then X
```

### 1.5 Live Kernel Diagnostics (`sysctl`)

```sh
sysctl hw.pagesize hw.memsize \
       hw.unixnu_dpu_ubwc_scanout kern.unixnu_dpu9_ubwc_diag \
       kern.unixnu_gpu_dcvs kern.unixnu_cpu_sched \
       vm.swapusage vm.swapin_iotier_boost vm.swapin_iotier_grants
```

---

## 2. Repository Architecture

This repository is the **device** layer for `uke` in the UniXNU format-2 layout (`schema_version = 2`):

- `board.toml`: OS profile (`macos-27.3-uke`), component selection, dynamic memory window / outside-memory exclusion map, payload & ADT configuration, kernel boot arguments.
- `feeds.toml`: Pinned upstream / local module revisions (`IOStorageFamily`, `sm7675`, `GopFramebuffer`, `AdrenoMetal`, `Adreno740`, `ShengUfs`, `Ath12kWifi`, `QcaBluetooth`, `QcomDwc3`, etc.).
- `dts/uke.dts`: SM7675 / `uke` device tree (`dram_base = 0x80000000`, `dram_size = 0x80000000` for full low+high bank outside-memory adoption).
- `package/`: board-side kernel probes & drivers (`UkeDpu9Backend.cpp`, `UkeDpu9Sysctl.c`, `UkeGunyah{Abi.h,Probe.cpp,Service.cpp}`, `UkeAudioProbe.cpp`, `GpuPowerProbe.cpp`, `GpuLlcc.h`, `CpuFreqProbe.cpp`, `WifiAth11k.cpp`, `WifiAwdl.{cpp,h}`, `KeyboardCover.cpp`, `AppleARMBacklight.cpp`, `UkeSleep.cpp`, `minimal-appleacm/`, `minimal-applesep/`, etc.).
- `drivers/`: board-side driver trees (`Adreno740`, `GopFramebuffer`, `ShengUfs`, `ArmCpu`, `Ath12kWifi`, `NativeNovatekTouch`, `QcaBluetooth`, `QcomDwc3`, `QcomIris`, etc.).
- `patches/exp-16k/`: 16 KiB kernel & macOS memory/swap/codesign patch set (`macos-swapin-io-priority.patch`, `macos-jetsam-swap-policy.patch`, `cshash-timebase-fixup-revalidation.patch`, `aksstate-pr4-code.patch`).
- `tools/`: macOS userland utilities (`tools/sep/`, `tools/rotationsync/`, `tools/gunyah/`).
- `scripts/` & `.github/workflows/`: Linux cross-build & GitHub Actions macOS CI workflows (`.github/patches/a732-pr81-on-82c2454f.patch`).

### Related Repositories

| Layer | Repository | Branch / Role |
| --- | --- | --- |
| **Core** | [`TongHuaQWQ/UniXNU-upstream`](https://github.com/TongHuaQWQ/UniXNU-upstream) (fork of [`UniXNU/UniXNU`](https://github.com/UniXNU/UniXNU)) | Upstream alignment & PR branches |
| **Device** | [`TongHuaQWQ/macOS-ForUke`](https://github.com/TongHuaQWQ/macOS-ForUke) (this repo) | `main` — `uke` board config, DTS, drivers, probes & userland tools |
| **Bootloader** | [`TongHuaQWQ/DarwinBoot`](https://github.com/TongHuaQWQ/DarwinBoot) (fork of [`UniXNU/DarwinBoot`](https://github.com/UniXNU/DarwinBoot)) | `r16-uke` — `DarwinBoot@59fcf5d` + `.lzma` loader + 32 MiB 16K alignment |
| **SoC** | [`Allenwdk/UniXNU-sm7675-common`](https://github.com/Allenwdk/UniXNU-sm7675-common) | SM7675 shared SoC platform layer |
| **UEFI** | [`Allenwdk/uefi-uke`](https://github.com/Allenwdk/uefi-uke) (Mu-Silicium fork) | `uke` UEFI firmware (`SILICIUM_UEFI.fd`) |
| **Community Drivers** | [`TongHuaQWQ/MinimalAppleACM`](https://github.com/TongHuaQWQ/MinimalAppleACM) · [`TongHuaQWQ/MinimalAppleSEP`](https://github.com/TongHuaQWQ/MinimalAppleSEP) | Standalone `MinimalAppleACM` & `MinimalAppleSEP` (`QTEE + UFS RPMB`) |

---

## 3. Build & Flash Overview

```sh
# 1. Build prelinked kernel, payload & vendor_boot
./unixnu build prelink -D ../macOS-ForUke
./unixnu build payload -D ../macOS-ForUke --kernel <kernel.macho> \
    --owner-trust-cache <trustcache> --data-ramdisk <data-ramdisk.img> \
    --gpu-addon <gpuaddon> --unique-chip-id <HEX>
./unixnu vendor_boot -D ../macOS-ForUke --stock <stock-vendor_boot_a.img> \
    --ramdisk <payload.img> -o vendor_boot_round-<tag>.img

# 2. Flash paired images (do NOT erase userdata unless rebuilding root/Data)
fastboot --set-active=a
fastboot flash boot_a        boot-round-<tag>.img
fastboot flash vendor_boot_a vendor_boot_round-<tag>.img
fastboot reboot
```

To restore stock Android / TWRP:

```sh
fastboot flash boot_a        stock-boot_a.img
fastboot flash vendor_boot_a stock-vendor_boot_a.img
fastboot reboot
```

---

## 4. Known Gaps & Roadmap

1. **Gunyah EL2 `virtio-blk` / `virtio-net`**: ABI v2 (`MEM_APPEND`, 16 MiB `MEM_SHARE`, 2-vCPU SMP, Doorbell SPI 16) is hardware-verified; next step is bundling Alpine `virtio_mmio.ko`/`virtio_blk.ko`/`ext4.ko` into `initramfs` for persistent `/dev/vda` rootfs and adding `virtio-net`.
2. **AirDrop OTA verification**: `awdl0` is active with live PSF/MIF/Service TLV TX; verify end-to-end file transfer with an iPhone/Mac.
3. **Native Vulkan WSI research**: Evaluating native Mesa Turnip Darwin WSI vs. `MoltenVK 1.4.2 → NativeAdrenoMetalV2` for Vulkan workloads.
4. **Upstream PRs**: Continuing to upstream `uke` improvements to `Allenwdk/UniXNU-uke` and `UniXNU`.

---

## 5. Compliance & Disclaimer

This repository follows [UniXNU](https://github.com/UniXNU/UniXNU) open-source compliance rules and **never distributes proprietary Apple or Qualcomm binaries** (IPSW, KDK, trust cache, Data seed, vendor firmware, or device backups).
