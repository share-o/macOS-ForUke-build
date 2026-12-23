# GunyahHV — SM7675 / macOS (UniXNU) 全栈 ARM64 虚拟化架构蓝图（未启用骨架）

> **状态**：**蓝图与代码骨架（未接入构建、默认不启用）**。
> 现役已真机通关的 `bt316` 驱动与 `uke-vmm` 位于 `package/UkeGunyah*.{h,cpp}` 与 `tools/gunyah/`，本目录仅用于定义下一阶段完整架构边界、接口契约与分步实现清单，让后续开发者或 AI 代理接手即可按图施工，**不影响现有 `bt316` 内核与工具**。

---

## 1. 全栈目标架构图（6 层）

```text
+-------------------------------------------------------------------------+
| L6 · 上层生态 / 用户入口                                                  |
|   [uke-vmm CLI]   [轻量容器/Alpine/Debian]   [外部 VMM: QEMU/crosvm*]   |
+------------------------------------+------------------------------------+
                                     |
+------------------------------------v------------------------------------+
| L5 · 兼容接口层 (include/hv_compat.h)                                    |
|   类 Apple Hypervisor.framework 风格 C API + Gunyah 原生扩展              |
|   (hv_vm_create / hv_vcpu_create / hv_vcpu_run / irq_inject)            |
+------------------------------------+------------------------------------+
                                     |
+------------------------------------v------------------------------------+
| L4 · 用户态 VMM 设备模型与调度层 (include/virtio_mmio.h, src/*_stub.c)    |
|   +-----------------+  +-----------------+  +-------------------------+ |
|   | Multi-vCPU Pool |  | UART 16550A/PL  |  | virtio-mmio v2 总线      | |
|   | (pthread 调度)  |  | (已通关: ttyS0) |  | blk / net / rng / 9p    | |
|   +-----------------+  +-----------------+  +-------------------------+ |
|   +-------------------------------------------------------------------+ |
|   | FDT v2 生成器 (cpus@0..N, GICv3, virtio-mmio, gunyah bell-*)       | |
|   +-------------------------------------------------------------------+ |
+------------------------------------+------------------------------------+
                                     |  IOConnectCallScalarMethod /
                                     |  IOConnectMapMemory64 (SHM + RAM*)
+------------------------------------v------------------------------------+
| L3 · macOS XNU IOKit 控制面 (package/UkeGunyahService.cpp, ABI v2)       |
|   UkeGunyahService + UkeGunyahUserClient                                |
|   [已通关: 6 selectors + SHM 零拷贝]                                     |
|   [待扩充: 多 vCPU Cap / Doorbell IRQ 注入 / RAM 用户态直映]              |
+------------------------------------+------------------------------------+
                                     |  HVC / RM RPC / SCM HYP_ASSIGN
+------------------------------------v------------------------------------+
| L2 · XNU 底层虚拟化引擎 (package/UkeGunyahProbe.cpp)                     |
|   [已通关: 64 MiB 预留池 + scatter-gather MEM_LEND + MEM_SHARE + 无泄漏] |
|   [待扩充: MEM_APPEND (256-512 MiB) + 多 vCPU Cap 枚举 + Doorbell Cap]   |
+------------------------------------+------------------------------------+
                                     |  ARM64 HVC (SMCCC)
+------------------------------------v------------------------------------+
| L1 · 高通 Gunyah EL2 Hypervisor & Resource Manager (SM7675 原厂固件)     |
|   Stage-2 MMU 隔离 | Proxy vCPU 调度 | MMIO Exit | PSCI | Doorbell IRQ   |
+-------------------------------------------------------------------------+
```

---

## 2. 当前真实进度评估（对比目标架构图）

以 **`bt316`**（2026-12-18 真机已跑通交互式 Alpine Linux 6.12 + `fastfetch`）为基准，整体距离完整实用级 ARM64 虚拟化栈大约走完了 **50%–55%**（其中最难、最不可控的 **EL2 硬件与固件壁垒已经 100% 打穿**，剩下的几乎全是标准工程代码）：

| 层级 | 当前完成度 | 已实证打通（`bt316`） | 距离完整架构还差什么 |
|---|---|---|---|
| **L1 · Gunyah EL2 固件** | **100%** | RM RPC、SCM `HYP_ASSIGN`、独占 `MEM_LEND`、`/reserved-memory` `MEM_SHARE`、MMIO Exit、PSCI `SYSTEM_OFF` 全部实证可用 | 无固件阻塞，仅待按协议启用 Doorbell / 多 vCPU |
| **L2 · XNU 底层引擎** | **~75%** | 64 MiB 开机预留池（`pool=64M(1c)`）、scatter-gather `MEM_LEND`、8 字节 `VM_STOP` + `BUSY(20)` 零泄漏回收 | ① `MEM_APPEND (0x51000018)` 扩容到 **256–512 MiB**；② 枚举多个 vCPU CapID；③ 解析并触发 Gunyah Doorbell CapID |
| **L3 · IOKit 控制面** | **~70%** | `UkeGunyahService` / `UkeGunyahUserClient` 6 个 selector + SHM 零拷贝映射 + `clientClose` 兜底 | 扩展 ABI v2（`include/gunyah_hv_abi_v2.h`）：`VcpuRun(vcpu_idx)`、`IrqInject(irq_id)`、可选 Guest RAM 用户态映射（供 virtio-mmio 直接读写 virtqueue） |
| **L4 · VMM 设备模型** | **~30%** | 16550A (`ttyS0`) 轮询双向串口、raw TTY、自动 Linux FDT 生成 | ① **Guest RAM 共享访问**（virtio 必须读写 Guest 内存中的描述符环，见下文关键技术注记）；② `virtio-mmio` 总线 + `virtio-blk`（持久化磁盘）；③ `virtio-net`（联网）；④ 多核 pthread vCPU 调度 |
| **L5 · 兼容层 (`hv_compat`)** | **~15%** | 已有 `tools/gunyah/uke_hv.h` 私有 C 封装 | 按 `include/hv_compat.h` 对齐类 `Hypervisor.framework` 语义，并清晰隔离 Gunyah 与 Apple HVF 的差异（代理启动、无任意 EL1 寄存器直写） |
| **L6 · 上层生态** | **~25%** | macOS 终端一行命令秒进 Alpine Linux 6.12 + `fastfetch` | 带磁盘/网络的完整 Debian/Alpine、SSH 端口转发、轻量容器运行 |

> **关键技术注记（virtio 的前置条件）**：
> 在 `bt312`–`bt316` 中，主 RAM 是独占 `MEM_LEND`（Host 无法在 VM 运行期间直接读写主 RAM，否则触发 Stage-2 保护），只有 4 KiB 共享页是 `MEM_SHARE`。
> **下一步做 `virtio-blk` / `virtio-net` 时，有两种路线可二选一**：
> - **路线 A（推荐，最简单且与现有 `bt316` 100% 兼容）**：将 `/reserved-memory/shm@<ipa>` 扩大至 **4–16 MiB**（仍走 `MEM_SHARE`），在 Linux DTB 中将该段声明为 `virtio` 设备的 `memory-region`（DMA bounce pool），`virtio` 描述符和 I/O 缓冲全部落在该共享区，用户态 VMM 经 `IOConnectMapMemory64` 直接零拷贝读写，**无需打破主 RAM 的独占 `MEM_LEND` 限制**！
> - **路线 B（长期）**：继续验证 Gunyah RM 对非保护 VM 主 RAM `MEM_SHARE` 的额外条件（如 DTB 标志或认证类型）。

---

## 3. 分阶段施工路线图（供后续接手按序推进）

| 里程碑 | 目标 | 涉及文件 | 验收标准 |
|---|---|---|---|
| **M1 · 内存扩容至 256–512 MiB** | 支持 `MEM_APPEND (0x51000018)`，解除 12 块上限，`gunyah-pool-mb=256` | `package/UkeGunyahProbe.cpp`、`include/gunyah_hv_abi_v2.h` | `ioreg` 见 `pool=256M(...)`，Linux `free -m` 可见 ~210 MiB 空闲内存 |
| **M2 · 多核 vCPU（2–4 核）** | FDT 生成 `cpu@0..3`，`VM_GET_HYP_RESOURCES` 收集全部 `type==4` CapID，多线程 `vcpu_run` | `package/UkeGunyahProbe.cpp`、`src/vcpu_pool_stub.c`、`src/fdt_v2_stub.c` | Linux `nproc` 输出 `4`，`fastfetch` 显示多核 CPU |
| **M3 · Doorbell 虚拟中断注入** | FDT 加入 `gunyah-vm-config/vdevices/bell-*`，内核导出 `IRQ_INJECT` 调用 `gh_hcall_dbl_send` | `package/UkeGunyahProbe.cpp`、`UkeGunyahService.cpp`、`src/fdt_v2_stub.c` | Linux `/proc/interrupts` 收到虚拟 SPI 中断，串口切回中断驱动、空闲零轮询 |
| **M4 · `virtio-blk` 持久化磁盘** | 扩大 `MEM_SHARE` DMA 池（4–16 MiB）+ `virtio-mmio` 总线 + `virtio-blk` 对接宿主机 `.img` | `include/virtio_mmio.h`、`src/virtio_blk_stub.c` | Linux 挂载 `/dev/vda` ext4 根分区，重启后文件持久化保留 |
| **M5 · `virtio-net` 联网 + `hv_compat`** | 对接 macOS `utun` 或用户态 NAT，补齐 `hv_compat.h` 封装 | `src/virtio_net_stub.c`、`include/hv_compat.h` | Linux 内可执行 `apk update && apk add` 正常联网 |

---

## 4. 目录文件说明（全部未启用）

- `include/gunyah_hv_abi_v2.h`：下一代 IOKit ABI v2 草案（扩容、多核 vCPU、Doorbell IRQ、大 SHM DMA 池）。
- `include/hv_compat.h`：类 `Hypervisor.framework` C 兼容层接口定义与 Gunyah 语义映射注释。
- `include/virtio_mmio.h`：通用 `virtio-mmio` v2 设备寄存器与 virtqueue 框架接口。
- `src/vcpu_pool_stub.c`：多核 pthread vCPU 调度器骨架。
- `src/fdt_v2_stub.c`：多核 + GICv3 + `virtio-mmio` + Doorbell FDT 生成骨架。
- `src/virtio_blk_stub.c`：`virtio-blk` 块设备骨架。
- `src/virtio_net_stub.c`：`virtio-net` 网卡骨架。
