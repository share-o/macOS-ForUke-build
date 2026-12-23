# macOS-ForUke（小米平板 7 / POCO Pad X1 · `uke`, SM7675）

[English](README.md)

基于 **UniXNU**（format-2 设备仓架构）在 **Xiaomi Pad 7 / POCO Pad X1（`uke`，骁龙 7+ Gen 3 / SM7675，Adreno 732，8 GiB RAM，11.2 英寸 3200×2136 144 Hz LCD）** 上通过 UEFI 原生运行 **macOS 27.3（`26C5035r`，profile `macos-27.3-uke`）** 的板级仓库。

---

## 硬件实证状态（2026-12-20 · `exp16k-r11`）

| 模块 | 状态 | 真机实证摘要 |
| --- | --- | --- |
| **原生 16 KiB 页内核 + 32 KiB 核栈** | ✅ 真机实证 | `hw.pagesize = 16384`（`TG0=2 / TG1=1 / T0SZ=T1SZ=17`）+ 32 KiB 内核栈防 APFS 爆栈 + 4 KiB GPU SMMU 与 4 KiB Gunyah/Linux 混合页粒度隔离 |
| **内存（7.19 GiB）与 Swap 策略** | ✅ 真机实证 | 8 GiB 整机可用 **7.19 GiB**（`7,717,634,048 B`）+ 合齐官方 8/8 内存/Swap 优化（2.5 GiB 压缩池封顶、`vm.swapin_iotier_boost=1` 前台换入 `TIER0` UFS 提权、`macos-jetsam-swap-policy` 防误杀后台、UFS 4.0 加密 APFS Swap） |
| **GPU、`NativeMetal V2` 与端到端 UBWC 4.0** | ✅ 真机实证 | Adreno 732 (`0x43030b00`) 运行 `UniXNU/NativeMetal@82c2454f + PR #81` + SM7675 `UkeDpu9Backend` 端到端 UBWC 4.0 直出（`dpu-ubwc=2`，`MDSS_UBWC_DEC=0x40030001`，零解码错误，单层双管统一拓扑防开机闪白）+ 3.2 MiB LLCC + Iris 3.0 VPU |
| **144 Hz VFP 变频、HiDPI 与自动旋转** | ✅ 真机实证 | `GopFramebuffer` PR #18 (`protectionBits()=0`) & PR #19 + 7 档 VFP 零抖动动态刷新率（`30/48/50/60/90/120/144 Hz`，`UkeAutoDfps`）+ 5 档 2× HiDPI + Display P3 + 内核原生背光（`15%–90%`）+ 四向重力自动旋转 |
| **大小核 / L3 / GPU 全栈调度** | ✅ 真机实证 | SM7675 大小核动态推荐核心掩码 + 动态 EPSS L3 调频（`kern.unixnu_cpu_sched`）+ Adreno 732 9 档阶梯 DCVS（`500–950 MHz`）与 `tsens1` 90–95°C 温控（`kern.unixnu_gpu_dcvs`） |
| **存储（UFSHCI 4.0 MCQ）** | ✅ 真机实证 | 原生 8 队列无锁 UFSHCI 4.0 MCQ（`ShengUfs#21` 16K 页对齐修复，顺序读 **3.22 GB/s**、写 **2.85 GB/s**、4K 随机读 **80k IOPS**） |
| **四扬声器音频与内建麦克风** | ✅ 真机实证 | 4×FS19xx 内建四扬声器（`LPAIF_VA` 4ch TDM）+ WCD939x SoundWire 内建麦（`48 kHz`，低延迟 ~30 ms） |
| **Wi-Fi、AWDL (`awdl0`) 与蓝牙** | ✅ 真机实证 | WCN6750（`ath11k` AHB，WB-IS 一致性 DMA，`Ath12kWifi#18` 数据面）+ `awdl0`（`wifip2pd`/`sharingd` 在线）+ `QcaBluetooth`（3 Mbaud 蓝牙音频） |
| **磁吸键盘套、触控板与电源管理** | ✅ 真机实证 | `nanosic,803` / `WN8030`（`devauth` TA 迁入 `__UNIXNU_RO,__firmware` 零掉线）+ 原生 `AppleMultitouchDriver` 120 Hz 触控板 + 真深度休眠 / 磁吸合盖唤醒 + 正常重启与拔线关机 |
| **图形化授权与 SEP（`MinimalAppleACM` / `MinimalAppleSEP`）** | ✅ 真机实证 | Fail-Closed `AppleCredentialManager`（`acm=3`，300 s 单调 TTL）+ `MinimalAppleSEP`（`sep=3`，只读 `QTEE + UFS RPMB backend=3`，`AppleKeyStoreState#4`）+ OpenDirectory PBKDF2 自动同步守护（`tools/sep/`） |
| **Gunyah EL2 硬件虚拟化（`uke-vmm`）** | ✅ 真机实证 | SM7675 Gunyah EL2 控制面（`UkeGunyahService` ABI v2：512 MiB `MEM_APPEND`、16 MiB `MEM_SHARE` DMA 池、多核 vCPU SMP、Doorbell 中断），在 16 KiB macOS 终端内秒启 4 KiB ARM64 Alpine Linux 6.12 + `fastfetch` |

---

## 1. 刷机后必看配置与常见问题（重要！）

### 一、解决修改登录密码失败（`passwd` / 系统设置改密报 `AKS Code: e00002c7`）

新刷入的 macOS 27.3 `unixnu` 管理员账号默认被 `opendirectoryd` 判定为可启用 **SecureToken**，改密时会强行请求创建全机首个硬件 SecureToken/LocalPolicy AKS verifier，而当前 `AppleKeyStore` 不支持该调用并直接返回 `0xe00002c7 (kIOReturnUnsupported)`，导致系统设置改密和 `passwd` 均报 `ODErrorCredentialsOperationFailed`。

**解决方法（在平板 macOS 终端执行一次即可）：**
```sh
sudo dscl . -append /Users/unixnu AuthenticationAuthority ";DisabledTags;SecureToken"
```
执行后，**系统设置 → 更改登录密码** 以及终端 `passwd` 都会直接恢复正常，无需手动改写 `ShadowHashData`。

### 二、启用 `MinimalAppleACM` + `MinimalAppleSEP` 密码自动同步（`acm=3 sep=3`）

如果你在启动参数中启用了 `acm=3 sep=3`（图形化密码授权与 `keybag 3` 校验），建议安装配套的用户态 OpenDirectory 同步守护（`tools/sep/`），这样你在系统设置改密后会在 ~45 ms 内自动热更新 `MinimalAppleSEP` 中的 PBKDF2-SHA512 校验哈希（全程不落明文）：

```sh
# 在平板端编译并安装（需已安装 Xcode CLT / clang）：
clang -O2 -Wall -framework IOKit -framework CoreFoundation \
    tools/sep/uke-sep-tool.c -o /usr/local/bin/uke-sep-tool
sudo codesign -s - -f /usr/local/bin/uke-sep-tool

sudo cp tools/sep/com.uke.sep-sync.plist /Library/LaunchDaemons/
sudo chown root:wheel /Library/LaunchDaemons/com.uke.sep-sync.plist
sudo chmod 644 /Library/LaunchDaemons/com.uke.sep-sync.plist
sudo launchctl bootstrap system /Library/LaunchDaemons/com.uke.sep-sync.plist

# 查看同步与 keybag 3 状态
sudo /usr/local/bin/uke-sep-tool status
```

### 三、在 macOS 终端内通过 Gunyah EL2 启动 ARM64 Linux（`uke-vmm`）

启动参数加入 `gunyah-probe=1`（开机早期预留 64 MiB 连续物理池，可用 `gunyah-pool-mb=<N>` 调整或 `gunyah-pool-mb=0` 关闭），在平板端编译 `uke-vmm`：

```sh
clang -O2 -Wall -Wextra -pthread -framework IOKit -framework CoreFoundation \
    tools/gunyah/uke-vmm.c -o /usr/local/bin/uke-vmm
sudo codesign -s - -f /usr/local/bin/uke-vmm

# 查看虚拟化能力与运行内置 EL1 自检
/usr/local/bin/uke-vmm info
/usr/local/bin/uke-vmm selftest

# 启动双核 ARM64 Alpine Linux（退出可输入 poweroff -f 或按 Ctrl-A 再按 X）
/usr/local/bin/uke-vmm linux /Users/Shared/linux/Image \
    --initrd /Users/Shared/linux/initramfs.cpio.gz \
    --mem-mb 64 --cpus 2
```

### 四、常用启动参数与实时遥测

- **推荐额外启动参数**：`gpu-metal=2 dpu-ubwc=2 acm=3 sep=3 gunyah-probe=1`
- **实时遥测命令**：
  ```sh
  sysctl hw.pagesize hw.memsize hw.unixnu_dpu_ubwc_scanout \
         kern.unixnu_dpu9_ubwc_diag kern.unixnu_gpu_dcvs kern.unixnu_cpu_sched \
         vm.swapusage vm.swapin_iotier_boost vm.swapin_iotier_grants
  ```

---

## 2. 仓库结构与关联项目

- `board.toml` / `feeds.toml` / `dts/uke.dts`：板级配置、组件钉版本、SM7675 设备树与动态内存回收映射。
- `package/`：板级内核驱动与探针（`UkeDpu9Backend.cpp`、`UkeGunyah*`、`GpuPowerProbe.cpp`、`CpuFreqProbe.cpp`、`UkeAudioProbe.cpp`、`WifiAth11k.cpp`、`WifiAwdl.{cpp,h}`、`KeyboardCover.cpp`、`AppleARMBacklight.cpp`、`UkeSleep.cpp`、`minimal-appleacm/`、`minimal-applesep/` 等）。
- `drivers/`：板级驱动树（`Adreno740`、`GopFramebuffer`、`ShengUfs`、`ArmCpu`、`Ath12kWifi`、`NativeNovatekTouch`、`QcaBluetooth`、`QcomDwc3`、`QcomIris` 等）。
- `patches/exp-16k/`：16 KiB macOS 专用 XNU/驱动补丁集。
- `tools/sep/` 与 `tools/gunyah/`：用户态配套工具（`uke-sep-tool`、`com.uke.sep-sync.plist`、`uke-vmm`、`uke_hv.h`、`virtio_blk.h`）。

---

## 3. 合规声明

本仓库严格遵守 [UniXNU](https://github.com/UniXNU/UniXNU) 开源合规准则，**绝不分发任何 Apple 或 Qualcomm 私有二进制资产**（IPSW、KDK、trust cache、Data seed、原厂固件或整机备份）。
