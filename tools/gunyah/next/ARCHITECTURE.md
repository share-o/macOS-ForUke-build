# SM7675 Gunyah EL2 全栈虚拟化架构蓝图（未启用骨架 / Next-Gen Scaffold）

> **状态**：⚠️ **仅蓝图与接口骨架，未接入编译（Not Enabled）**。
> 当前真机稳态基线仍是 `bt316`（`UkeGunyahProbe.cpp` + `UkeGunyahService.cpp` + `tools/gunyah/uke-vmm.c`），已实证在 macOS 27.3 终端内秒启 64 MiB Alpine Linux 6.12 + `fastfetch`。
> 本目录（`tools/gunyah/next/`）为后续会话预留**架构图、分层接口草案与设备模拟骨架**，方便接手者直接按阶段启用，不破坏现有可用链路。

---

## 1. 全栈分层架构图（当前进度 vs 目标终态）

```text
+==============================================================================+
| L5 · Guest OS / 工作负载层                                                    |
|   [✅ 已通] Alpine Linux 6.12 + BusyBox + fastfetch (64 MiB initramfs)        |
|   [⬜ 待做] 持久化发行版 (Debian/Alpine ext4) / 联网 apk/apt / Docker 容器     |
+==============================================================================+
                                      ^
                     MMIO Trap (UART / virtio-mmio) + vIRQ (Doorbell)
                                      |
+==============================================================================+
| L4 · macOS 用户态 VMM & 外设模拟层 (tools/gunyah/uke-vmm.c + next/)           |
|   [✅ 已通] 16550A (0x09001000, irq=0 轮询) / PL011 (0x09000000) 串口         |
|   [✅ 已通] 原始 TTY 交互 / 自动 Linux FDT 生成 / PSCI 关机与 Ctrl-A X 退出    |
|   [⬜ 待做] virtio-mmio 传输层 (next/virtio_mmio.h)                           |
|   [⬜ 待做] virtio-blk 持久化磁盘 (next/virtio_blk_stub.c)                     |
|   [⬜ 待做] virtio-net 联网 (utun/NAT, next/virtio_net_stub.c)                |
|   [⬜ 待做] 多核 vCPU pthread 调度循环 (2~4 vCPUs)                            |
+==============================================================================+
                                      ^
                   uke_hv.h (当前) / hv_compat_draft.h (可选 HVF 适配)
                                      |
+==============================================================================+
| L3 · 用户态虚拟化抽象层 (tools/gunyah/uke_hv.h + next/hv_compat_draft.h)      |
|   [✅ 已通] uke_hv_vm_create / map_shm / load / start / vcpu_run / destroy    |
|   [⬜ 待做] 扩展多 vCPU / Doorbell 注入 / 对接 crosvm 或 QEMU gunyah 后端     |
|   [⚠️ 边界] Gunyah 为 Proxy-VM 模型，不支持 Apple HVF 任意寄存器读写           |
+==============================================================================+
                                      ^
                        IOKit IOConnectCallScalarMethod / MapMemory64
                                      |
+==============================================================================+
| L2 · XNU 内核控制面 (package/UkeGunyah{Abi.h,Probe.cpp,Service.cpp})          |
|   [✅ 已通] UkeGunyahService + UkeGunyahUserClient (6 selectors + SHM 映射)   |
|   [✅ 已通] 开机 3s 预留 64 MiB 物理内存池 (pool=64M(1c)，免疫 4KB 碎片化)     |
|   [✅ 已通] 独占 MEM_LEND + /reserved-memory MEM_SHARE + 零泄漏 teardown       |
|   [⬜ 待做] ABI v2 (next/uke_gunyah_abi_v2_draft.h):                          |
|             ① MEM_APPEND (0x51000018) 扩容内存池至 256~512 MiB                |
|             ② 多 vCPU CapID 枚举 (VM_GET_HYP_RESOURCES type==4)               |
|             ③ Gunyah Doorbell Cap 枚举与 hypercall 注入 (vIRQ)                |
+==============================================================================+
                                      ^
                     HVC (Gunyah Hypercall) + RM RPC + QTEE SCM
                                      |
+==============================================================================+
| L1 · 硬件与固件层 (SM7675 Gunyah EL2 + Resource Manager + QTEE SCM)           |
|   [✅ 已通] VM_ALLOC / SCM HYP_ASSIGN / MEM_LEND / MEM_SHARE / VM_CONFIG_IMAGE|
|   [✅ 已通] VM_INIT / VM_GET_HYP_RESOURCES / VM_START / vcpu_run / MMIO Exit  |
|   [✅ 已通] VM_STOP(8B FORCE_STOP) / VM_RESET / VM_DEALLOCATE / MEM_RECLAIM   |
+==============================================================================+
```

---

## 2. 距离完整架构图的进度评估（总体完成度 ~55%）

| 阶段 | 模块 | 当前状态 | 剩余工作量与关键动作 |
|---|---|---|---|
| **M0 (已完成)** | EL2 生命周期 + IOUserClient + 64M 池 + 串口 Linux | **100%** | 已在 `bt316` 真机实证通过 |
| **M1 (内存扩容)** | `MEM_APPEND` + 256–512 MiB 内存池 | **0%** | 内核侧 1 轮改动（~100 行 C++），放宽 `kMaxGuestChunks` 并分段 `MEM_APPEND(0x51000018)` |
| **M2 (持久化磁盘)** | `virtio-mmio` + `virtio-blk`（先轮询，后中断） | **框架已备** | 纯用户态 `uke-vmm` 开发（无需刷内核！），直接填满 `virtio_mmio.h` + `virtio_blk_stub.c` |
| **M3 (中断与多核)** | Gunyah Doorbell (vIRQ) + 多 vCPU CapID | **接口已备** | 内核解析 `VM_GET_HYP_RESOURCES` 的 `type==4`(vCPU) 与 `type==0/1`(Doorbell)，新增 ABI v2 selector |
| **M4 (联网与生态)** | `virtio-net` (macOS `utun`/slirp) + `virtio-fs` / crosvm | **框架已备** | 纯用户态开发，填满 `virtio_net_stub.c`，实现 Guest 内 `apk add` / SSH / 容器 |

> **关键认知**：
> - 最难的 **L1（Gunyah 协议/SCM 规则）和 L2（XNU 内核驱动 + 碎片化内存池）已经攻克 80%+**；
> - 接下来 M2/M4（磁盘、网络、设备模拟）几乎全是**纯用户态代码**，可以在平板上秒级 `clang` 重编验证，不需要反复刷 `vendor_boot`；
> - 只需要再动 **1–2 轮内核**（M1 `MEM_APPEND` 扩容 + M3 多 vCPU/Doorbell），整张架构图就能完全闭环。

---

## 3. 本目录文件清单（均未启用）

| 文件 | 作用 | 启用时机 |
|---|---|---|
| `uke_gunyah_abi_v2_draft.h` | 内核/用户态 ABI v2 草案（多 vCPU 索引、Doorbell 注入、扩容上限） | 实施 M1 / M3 时合并进 `package/UkeGunyahAbi.h` |
| `virtio_mmio.h` | VirtIO-MMIO v2 寄存器定义、Virtqueue 描述符与设备分发接口 | 实施 M2 时由 `uke-vmm.c` `#include` |
| `virtio_blk_stub.c` | 持久化磁盘块设备模拟骨架（对接 macOS 本地 `.img` 文件） | 实施 M2 时补全 `virtio_blk_handle_queue()` 并编译 |
| `virtio_net_stub.c` | 虚拟网卡骨架（对接 macOS `utun` 或用户态 NAT） | 实施 M4 时补全收发队列并编译 |
| `hv_compat_draft.h` | Apple `Hypervisor.framework` 兼容层草案与架构边界说明 | 实施 M4 探索 QEMU/crosvm 对接时参考 |

---

## 4. 16 KiB XNU 宿主适配清单（EL2 与 Linux Guest 保持 4 KiB）

> **架构定论**：宿主 XNU 升至原生 16 KiB 页对 Gunyah 虚拟化是**纯利好**（页表降为 1/4、大幅缓解 `bt314`/`bt315` 踩过的 4 KiB 物理内存碎片化，后续扩容 256–512 MiB VM 池更从容）；**Gunyah EL2（Stage-2）与 Linux Guest（Stage-1）保持 4 KiB 不动**（ARMv8/v9 硬件原生解耦，与 Apple Silicon 真机 OrbStack/UTM 架构一致，零额外性能损耗且直接复用上游发行版与 Docker 镜像）。

切 16 KiB 宿主内核时，Gunyah 侧仅需同步修改以下 2 处 4 KiB 硬编码（并做 1 项上线自检）：

1. **共享页 `shmSize` 升至 16 KiB（`16384`）**：
   - `package/UkeGunyahAbi.h`：`UKE_GUNYAH_DEFAULT_SHM_SIZE` 从 `4096ULL` 改为 `16384ULL`（或动态按 `PAGE_SIZE` 对齐）；
   - `package/UkeGunyahProbe.cpp` / `package/UkeGunyahService.cpp`：`shmSize` 对齐掩码改为 `0x3fffULL`（`page_size - 1`），FDT `/reserved-memory/shm` 长度同步改为 16 KiB，防止 `IOConnectMapMemory64` 向上取整时触发长度校验失败或越界暴露相邻 12 KiB 内核内存。
2. **`scmBuf` 显式按 `PAGE_SIZE`（16 KiB）申请**：
   - `package/UkeGunyahProbe.cpp` 中 QTEE SCM 参数缓冲区脱离 `4096` 常量，统一使用 `page_size` 申请并对齐（16 KiB 天然满足 SCM / `MEM_LEND` / `MEM_SHARE` 的 4 KiB 对齐要求）。
3. **上线前 5 秒自检**：
   - 切 16 KiB 内核后先跑 `/usr/local/bin/uke-vmm info` + `uke-vmm selftest` + `uke-vmm linux`（4 KiB Alpine），确认 Gunyah EL2 放行 `TCR_EL1.TG0=2/TG1=1` 且 `mask=0x0 last_err=0` 零泄漏回收。
