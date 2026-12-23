# 小米平板 7（`uke`）macOS 27.3（`26C5035r`）实机点亮与排障记录

> 记录日期：2026-12-19  
> 测试硬件：Xiaomi Pad 7（`uke` / `2410CRP4CC`，8+256 GB UFS 4.0，天马屏 `tm`，原厂基线 `OS3.0.302.0.WOZCNXM`，已解 BL，槽位 `_a`）  
> 目标系统：macOS 27.3（`26C5035r`）+ `bt267d` 预链接内核 + `NativeAdrenoMetalV2`（`9ab2d5af`）

本文汇总本次从零编译到**成功点亮 macOS 27.3 图形桌面（Dock / Finder / 系统设置 / 屏幕键盘 / 天马触控 / Wi-Fi）**全过程中，所有经实机验证的根因定位、修复方案、有效启动参数与已知局限，供后续复现或继续排障参考。

---

## 1. 实机验证通过的关键修复（6 项）

### 1.1 UEFI 启动阶段 `Synchronous Exception at 0xA700DFAC`
- **现象**：刷入默认构建的 `boot_a.img` 后，UEFI SEC 阶段立即触发同步异常 `0xA700DFAC`。
- **根因**：`QcomPkg/Library/PlatformPeiLib` 扫描 `0xA7000000` 并跳转到 OS3 残留的 XBL `EFI_KERNEL_PROTOCOL->Lock->InitLock`。
- **修复**：在 `uefi-uke/Platforms/Xiaomi/ukePkg/uke.dsc` 中将 `PlatformPeiLib` 覆写为 `SiliciumNullPkg/Library/PlatformPeiLibNull/PlatformPeiLibNull.inf`，同时关闭未使用的 `UKE_VENDOR_BUTTONS=0`（改用纯开源 `UkeButtonsDxe`）并在 `RAW.inc` 中用 `UKE_VENDOR_HW == 1` 隔离 `SecParti.cfg`（对应上游 PR：`TongHuaQWQ/uefi-uke#7`）。
- **验证结果**：`Sec.dll` 不再包含 `FVLCK` 符号，100% 通过，音量键/电源键正常进入 DarwinBoot 菜单。

### 1.2 `WindowServer` 反复崩溃（`AMFI: Denying core dump`）与 `NativeAdrenoMetal.publish` 缺失
- **现象**：内核、触控、Wi-Fi、帧缓冲全部就绪后，`WindowServer` 在查询 `MetalPluginName`（`NativeAdrenoMetalV2`）后反复崩溃退出，无法点亮桌面；且 `gpu-metal=0` 无效，因为 macOS 27.3 `WindowServer` 在 `WSSystemCanCompositeWithMetal` 中强制要求 Metal。
- **根因**：反查 `NativeAdrenoMetalV2.bundle/Contents/MacOS/NativeAdrenoMetalV2`（文件偏移 `0xd5f83f`），V2 二进制实际检查的发布标记文件名是 **`GPUBundles/NativeAdrenoMetal.publish`**，而非仅 `NativeAdrenoMetalV2.publish`。
- **修复**：打包 `gpuaddon-macos27.bin`（`NGPUADD2`）时，同时写入：
  - `GPUBundles/NativeAdrenoMetal.publish`
  - `GPUBundles/NativeAdrenoMetalV2.publish`
- **验证结果**：补齐该标记后，19 文件 `gpuaddon-macos27.bin` 校验通过，`WindowServer` 正常拉起并稳定点亮 macOS 27.3 Metal 桌面。

### 1.3 256 GB UFS 4.0 写入 APFS 卡死
- **现象**：首次初始化或写入 Data 卷时，UFS 写操作挂死。
- **根因**：`ShengUfs` 默认开启 UFS 4.0 实验性 MCQ 多队列（`native-ufs-mcq=1`），在本机 256 GB UFS 4.0 颗粒上存在兼容性问题。
- **修复**：启动参数必须保留 **`native-ufs-mcq=0`**（首次建卷 `data-reset=1` 期间可配合 `data-fua=1` 兜底，日常启动去掉 `data-fua=1` 以免磁盘 I/O 显著降速）。

### 1.4 图形接管前秒重启
- **现象**：去掉 `-uketextconsole` 直接启动必然秒重启（4/4 对比验证）。
- **修复**：必须保留 **`-v -uketextconsole`**，跳过 `gc_graphics_boot` 阶段崩溃，等待 `WindowServer` 出帧后由 `NativeLegacyDisplay::handOffConsole()` 自动切入图形桌面。

### 1.5 缺少 `ethernet=1` 导致 `WindowServer` 永不启动
- **根因**：`package/ShengEthernet.cpp` 中 `clocksyncd` 依赖虚拟以太网接口（`ethernet=1`），缺失时系统卡在图形启动前。
- **修复**：保留 `board.toml` 默认的 `ethernet=1`。

### 1.6 无有线键盘时跳过设置向导与登录锁屏
- **现象**：在蓝牙不可用、且无 USB 有线键盘的条件下，首次开机进入 Setup Assistant 会停在「未检测到鼠标或触控板」提示；通过运行时 `LaunchDaemon` 热修 `/private/etc/kcpassword` 或 `dslocal` 用户 plist 会受 SIP 拦截或被 `sysadminctl` 清除，导致无法自动登录。
- **修复**：在 `macos-26` CI Runner 上使用官方脚本离线生成自动登录 Data 种子（`data.dbr`）：
  ```bash
  sudo python3 scripts/make-macos-data-seed.py "$OS_IMAGE" build/macos-data-seed/data.dbr \
    --gib 192 \
    --volume-uuid BB2462E2-040E-4F82-9C69-CACB7A872551 \
    --skip-setup \
    --user "<USER>:<PASS>" \
    --auto-login
  ```
- **验证结果**：首次携带 `data-reset=1` 启动将新 `data.dbr` 写入 UFS 尾部 `SHNGDATA` 后，无需键盘直接进入 macOS 27.3 桌面，可在「辅助功能」中打开虚拟键盘进行触屏输入。

---

## 2. 实机验证过的稳定启动参数

| 场景 | 推荐参数（叠加在 `board.toml` 默认参数之上） | 说明 |
| --- | --- | --- |
| 首次初始化 / 重置 Data 卷 | `gpu-metal=2 native-ufs-mcq=0 -v -uketextconsole data-reset=1` | 仅需启动一次，将 `scratch-data.img` 写入 UFS 尾部 192 GiB `SHNGDATA` |
| 日常进入桌面（已实测稳定） | `gpu-metal=2 native-ufs-mcq=0 -v -uketextconsole` | 去掉 `data-reset=1` 与 `data-fua=1`，不开启 `bluetooth=1` / `sep=3` |

---

## 3. 本机实测发现的局限与未解决项（`bt267d`）

1. **`bluetooth=1` 内核硬死机（5/5 复现）**
   - 开启 `bluetooth=1` 后，无论是否传 `bt-rails=0` 或 `usb=1`，内核在挂载完 `AppCryptex` 与 `owner Data: GPU addon` 后、打印 `[bluetooth dma]` 之前（`BluetoothProbe::resources()` 阶段）100% 硬卡死。
   - **规避**：默认启动项不带 `bluetooth=1`。
2. **`acm=3` 与 `sep=3` 的密码校验行为**
   - 系统设置中的图形密码解锁弹窗依赖 `acm=3`（`MinimalAppleACM`）。
   - 同时开启 `sep=3`（`MinimalAppleSEP`）但缺少用户态 PBKDF2 同步守护进程时，会触发 Fail-Closed 策略，导致所有 GUI 密码校验均被拒绝。
   - `MinimalAppleSEP` 本身不包含 FairPlay、Apple BAA 硬件证书与 iCloud ADP，无法用于完整 Apple ID / iCloud 认证。
3. **系统时钟与无线网络稳定性**
   - 无网络校时前系统时间可能回退到构建期时间，需联网或开启 `acm=3` 后手动校时；当前阶段 Wi-Fi 在图形桌面长时间运行时偶发断连。

---

## 4. Fastboot 刷写与原厂回滚备忘

- 刷入 macOS 三件套（仅首次需要刷 `userdata` 与 `boot_a`，后续调参只需单刷 `vendor_boot_a`）：
  ```powershell
  fastboot -S 256M flash userdata userdata-root.simg
  fastboot flash boot_a boot_a.img
  fastboot flash vendor_boot_a vendor_boot_a.img
  fastboot set_active a
  fastboot reboot
  ```
- 回滚官方 HyperOS（需切回原厂 Android `/data`，注意提前确认数据已清空、且**切勿执行 `flash_all_lock` 回锁 BL**）：
  - 回滚原版本 OS3：单刷原厂备份 `stock-boot_a.img` + `stock-vendor_boot_a.img` 后执行 `fastboot -w reboot`。
  - 升级官方线刷包（如 HyperOS 4）：校验官方 `.tgz` 的 MD5，审计 `flash_all.bat` 确认无 `oem lock` 后执行全分区线刷。
