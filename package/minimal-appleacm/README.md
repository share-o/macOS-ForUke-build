# MinimalAppleACM — Experimental ARM64 AppleCredentialManager Skeleton (`minimal-appleacm`)

> **Status**: Hardware-verified end-to-end (`0.9.1-hardened`, `bt234` → `bt243`). System Settings Gatekeeper ("Anywhere" / `spctl --status => assessments disabled`) and full `coreauthd`/`LocalAuthentication`/`authd` password authorization are verified on Xiaomi Pad 7 (`uke`, macOS 27.3 `26C5035r`).
>
> **Isolation**: Self-contained under `package/minimal-appleacm/`, strictly opt-in via boot-arg `uke-minimal-acm=1|2|3` (or short alias `acm=1|2|3`); disabled by default (`0`) with zero IORegistry footprint.

---

## 1. 背景与动机

在小米平板 7 (`uke`, SM7675) 运行 UniXNU macOS 27.3 (`26C5035r`) 时：
- 苹果原厂 `com.apple.driver.AppleCredentialManager.kext` 存在于 `26C5035r` `kernelcache` 中，但其 `OSBundleLibraries` 强依赖 `com.apple.driver.AppleSEPManager` 与 `com.apple.driver.IOSlaveProcessor`（Apple Silicon SEP 安全隔区协处理器栈），高通平台不存在该硬件，因此官方 `UniXNU` 在所有机型上均未将其预链接进内核。
- 虽然当前已通过 `AppleKeyStoreState`（`aks=1`、`aks-sls=3`）软件替代了基础密钥袋启动链路，且本地管理员账户 `unixnu`（显示名 `UniXNU`，密码 `unixnu`）在终端 `sudo` 下校验正常，但所有依赖 `LocalAuthentication` / `coreauthd` 的**图形化高权限授权弹窗**（例如系统设置「隐私与安全性 → 允许任何来源 / 仍要打开」、应用权限弹窗等）均会失败或拒绝授权，实机日志持续打印：
  ```text
  coreauthd: [com.apple.LocalAuthentication:ACM] ACMContextCreateWithFlags rc=-5.
  ```
- 同期社区（`UniXNU`、`AppleKeyStoreState`、`UniXNU-uke`、`macOS-DroidVM`）尚未提供软件版 ACM 替代方案。

本实验目录效仿 `MinimalAppleSMC` 的工程范式，构建一个**极简、可控、默认关闭、以实证审计驱动**的 ARM64 `AppleCredentialManager` 骨架，用来：
1. 在不触碰原厂 SEP 驱动栈、不影响现有稳定内核的前提下，验证 `coreauthd` 连接 `AppleCredentialManagerUserClient` 的 `IOServiceOpen` 与 `IOConnectCallMethod` 通信链路；
2. 在 Mode 2（系统审计模式）下捕获 `coreauthd` 真实发出的 `extPerformCommand` 命令码、输入/输出缓冲尺寸与头字节，为后续按需实现最小上下文创建与本地凭据校验提供一手协议证据。

---

## 2. `26C5035r` 内核缓存逆向基线（已实证）

通过对本地 `work/push/UniXNU-linux-build/out/ipsw/26C5035r/kernelcache.decompressed` 的符号与反汇编核查，已确认原厂 `AppleCredentialManagerUserClient` 的精确接口形态：

- **IOKit 匹配属性**（原厂 `Info.plist`）：
  - `IOClass`: `AppleCredentialManager`
  - `IOProviderClass`: `IOResources`
  - `IOUserClientClass`: `AppleCredentialManagerUserClient`
  - `OSBundleLibraries` 硬依赖：`AppleSEPManager`、`IOSlaveProcessor`
- **External Method 分发表（`sMethods` @ `0xfffffe000800a998`，共 3 个 selector）**：

| Selector | 原厂处理函数 | `checkScalarInputCount` | `checkStructureInputSize` | `checkScalarOutputCount` | `checkStructureOutputSize` | 说明 |
|---|---|---|---|---|---|---|
| `0` | `extPerformCommand` (`0xfffffe0009045058`) | `0` | `0xffffffff` (variable) | `0` | `0xffffffff` (variable) | 核心二进制命令通道（`acm_command_t`） |
| `1` | `extDoubleClick` (`0xfffffe0009045744`) | `0` | `0` | `1` | `0` | 侧边键双击确认查询（返回 `uint64_t`） |
| `2` | `extGetLoggingLevel` (`0xfffffe00090457c0`) | `0` | `0` | `1` | `0` | 查询 ACM 日志级别（返回 `uint64_t`） |

- **命令包基础校验（`_validateCommand` @ `0xfffffe00090460b8`）与线协议事实**：
  - 输入长度必须 `>= 8` 字节（`cmp x0, #7; b.ls ...`），前 4 字节为魔数 `"DRCS"`（小端 `0x53435244`），偏移 `+4` 处为命令码字节；
  - 响应缓冲**没有** 8 字节状态头，输出为纯原始载荷，错误码通过 IOKit `IOReturn` 传递；大缓冲请求通过 out-of-line `IOMemoryDescriptor`（`structureInputDescriptor`/`structureOutputDescriptor`）传输；
  - 已实证并实现的命令表（`acm=3`）：

| 命令码 | 原厂功能 | 输入/输出布局 | 当前实现状态 |
|---|---|---|---|
| `0x16` (22) | 特性探测 | `in=9`, `out=1` | ✅ 返回 `0x00`（1 B） |
| `0x24` / `0x34` / `0x01` | `ACMContextCreate*` | `in=8`, `out=21`（legacy `17`） | ✅ 返回 `16 B UKEACM 句柄 + 1 B flag + 4 B info` |
| `0x25` / `0x12` | `ACMContextCreateWithExternalForm` | `in=24`（头 + 16 B 句柄）, `out=9`（legacy `5`） | ✅ 校验句柄存在，返回 `valid=1 + flag + info` |
| `0x02` (2) | `ACMContextDelete` | `in=24`（头 + 16 B 句柄）, `out=0` | ✅ 释放句柄槽位 |
| `0x13` (19) | 上下文激活/检查 | `in=24`, `out=0` | ✅ 校验句柄存在 |
| `0x03` (3) | `ACMContextVerifyPolicyAndCopyRequirementEx` | `in>=24`, `out=20` | ✅ Fail-Closed 返回 `satisfied=0` + 16 B 叶节点需求 |
| `0x04` (4) | `ACMContextContainsCredentialTypeEx` | `in=32`（`+24` credType, `+28` purpose）, `out=4` | ✅ 按上下文 `credTypesMask` 返回 4 B 小端 `0/1` |
| `0x09` (9) | `ACMContextRemoveCredentialsByTypeAndScope` | `in=32`（`+24` credType, `+28` scope）, `out=0` | ✅ 清除 `credTypesMask` 对应位 |
| `0x28` (40) | `ACMContextSetData` | `in>=32`（`+24` type, `+28` len, `+32` data）, `out=0` | ✅ 存入上下文 `8 × 256 B` 键值槽（`len=0` 安全擦除并释放槽位） |
| `0x29` (41) | `ACMContextGetData` / `GetDataProperty` | `in>=29`（`+24` `prop<<16\|type`, `+28` `getSizeOnly`） | ✅ 仅 `prop==0` 且 `type=13\|14` 合成 32 B 种子，其余未命中及属性查表返回 `NotFound` |
| `0x19` (25) | `ACMGetEnvironmentVariable` | `in=12`（`+8` `varId`）, `out=26` (`var=69`) 或已存值 | ✅ `var=69` 返回 26 B `ACMPoolInfo`（`256/192`），其余查表 |
| `0x2c` (44) | `ACMSetEnvironmentVariable` | `in>=12`, `out=0` | ✅ 存入 `16 × 128 B` 环境变量表 |
| `0x1a` (26) | `ACMKernelControl` | `in=16\|17`, `out=8192` (`outDesc`) | ⏳ 保持 Fail-Closed，审计记录 |

---

## 3. 文件结构

```text
package/minimal-appleacm/
├── README.md                     # 本说明文档、26C5035r 实证协议表与实验路线图
├── MinimalAppleACMAbi.h          # UserClient selector、命令码、缓冲区尺寸常量与错误码
├── MinimalAppleACMRegistry.h     # 纯 C 命令审计器、上下文表、数据槽与环境变量表接口（零 XNU 依赖）
├── MinimalAppleACMRegistry.c     # 纯 C 状态机实现（含 IORegistry 持久化审计格式化）
├── MinimalAppleACM.h             # 内核启动入口 minimal_appleacm_probe() 与诊断统计数组
├── MinimalAppleACMProbe.cpp      # 延迟类注册入口（ukeClassBegin/End + boot-arg 门控）
├── MinimalAppleACM.cpp           # IOKit IOService + IOUserClient（IOMemoryDescriptor 读写 + 堆分配 Registry）
└── tests/
    └── minimal_acm_host_test.c   # Linux 宿主 ABI、审计格式化与全命令状态机单元测试
```

---

## 4. 安全设计原则（防副作用护栏）

1. **四档 boot-arg 门控（`uke-minimal-acm` 或短别名 `acm`）**：
   - `0`（默认，或未传该参数）：完全不注册任何 IOKit 服务，对系统零影响。
   - `1`（安全隔离模式）：仅以 `"MinimalAppleACM"` 名称注册服务。`coreauthd` 看不到它，只能由本地测试工具显式打开。
   - `2`（纯审计模式）：以 `"AppleCredentialManager"` 类与节点名发布，实时将所有命令与前 24 B hex 持久化至 IORegistry 属性 `MinimalACMAudit` / `MinimalACMStats`（摆脱 `dmesg` 回卷），所有命令均返回 `kIOReturnUnsupported`。
   - `3`（最小协议模式）：在 Mode 2 审计基础上，按已实证协议响应上述已实现命令，未实现命令仍严格 Fail-Closed。
2. **bt235 修订：类名必须是 `AppleCredentialManager`（实测 bt234 证伪了旧设计）**：
   - bt234 实测：`ioreg -r -n AppleCredentialManager`（节点名）能找到，`ioreg -r -c AppleCredentialManager`（类名）找不到，`coreauthd` 始终没有打开 UserClient（无 `client open`/`AUDIT`，仍 `ACMContextCreateWithFlags rc=-5`）。用户态 `IOServiceMatching` 按类名匹配，只改 `setName` 无效。
   - 现在 C++ 类为 `AppleCredentialManager` / `AppleCredentialManagerUserClient`（源文件名与静态初始化符号 `__GLOBAL__sub_I_MinimalAppleACM.cpp` 不变）。内核集合里没有原厂该 kext，故无元类冲突；仍只在 `acm=1|2` 才实例化，模式 1 节点名仍为 `MinimalAppleACM`。
3. **默认拒绝未实现的安全校验（Fail-Closed）**：
   - 骨架阶段绝不把未知的 `extPerformCommand` 盲目返回“验证通过”，确保不会在无意中破坏系统凭据完整性或引起 `coreauthd` 解析畸形响应崩溃。

---

## 5. 本地宿主自检（无需平板、无需交叉编译）

在 Linux 宿主上可直接编译并运行 ABI + 命令审计状态机单测：

```sh
cc -std=c11 -Wall -Wextra -Werror \
   -Iwork/push/uke-main-merge/package/minimal-appleacm \
   work/push/uke-main-merge/package/minimal-appleacm/tests/minimal_acm_host_test.c \
   work/push/uke-main-merge/package/minimal-appleacm/MinimalAppleACMRegistry.c \
   -o /tmp/minimal_acm_host_test && /tmp/minimal_acm_host_test
```

预期输出：
```text
minimal_acm_host_test: ALL PASSED (sizeof(MinimalACMCommandHeader)=8)
```

---

## 6. 实验路线图

- [x] **Step 0 — 骨架与宿主自检**：完成 `26C5035r` `AppleCredentialManagerUserClient` 三路 selector 与 `_validateCommand` 8 字节头逆向核实，落地纯 C 状态机、IOKit 骨架、boot-arg 门控与 Linux 宿主单元测试。
- [x] **Step 1 — 接入构建 & 类名匹配打通（`bt234` → `bt235`）**：证实 `IOServiceMatching` 按 C++ 类名匹配，改名 `AppleCredentialManager`/`AppleCredentialManagerUserClient` 后 `coreauthd` 成功打开 UserClient。
- [x] **Step 2 — 持久化 IORegistry 审计与 `IOMemoryDescriptor` 支持（`bt237`）**：补齐大缓冲描述符读写并发布 `MinimalACMAudit` 属性，完整捕获 `0x16`/`0x24`/`0x19`/`0x2c`/`0x1a` 等真实命令与载荷。
- [x] **Step 3a — 上下文生命周期、策略评估、数据读写与池信息（`bt238` → `bt242`）**：打通 `ACMContextCreateWithFlags`（`rc=0`）、`Delete`、`VerifyPolicy`、`GetData`/`SetData`（两阶段 `credentialEncodingSeed` 与 `setCredential`）、`externalizedContext` 及 `var=69` 上下文池信息（消除 `coreauthd` 误杀 `LAContext`）。
- [x] **Step 3b — 图形化授权弹窗端到端闭环验证（`bt243`）**：真机验证系统设置「隐私与安全性 → 允许任何来源」输入密码 `unixnu` 一次通过，`spctl --status` 成功切换为 **`assessments disabled`**（`cmds=320 unique=17 clients=18`，`coreauthd` 零崩溃）。
- [x] **Step 4 — 协议加固与实机双路径验收（`bt244` / `0.9.1-hardened`）**：补齐 `cmd=0x04`（`ACMContextContainsCredentialTypeEx`）与 `cmd=0x09`（`RemoveCredentialsByType`），每上下文数据槽扩容至 `256 B` 并支持 `len=0` 安全擦除；真机实证连续 2 次输错密码（30 次 `cmd=0x04` 全部返回 `ok` → `err=-7`）+ 第 3 次输入 `unixnu` 一次通过（`spctl --status => assessments disabled`）；经验沉淀至 `lessons/05-minimal-appleacm-and-gui-auth.md`。
