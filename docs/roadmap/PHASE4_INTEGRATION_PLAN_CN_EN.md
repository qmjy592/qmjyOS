# qmjyOS Phase 4 Integration Plan / 第四阶段系统集成计划

**Document status:** Proposed scope based on the repository snapshot reviewed on 2026-12-04.
**Phase status:** Not started as a release-acceptance phase. Individual foundations may already exist, but no Phase 4 completion claim is made.

本文档是根据 2026-12-04 源码快照整理的第四阶段建议范围。当前仓库此前没有正式的 Phase 4 定义；因此这里建立的是可审计的建议验收基线，不把目录、接口或局部实验实现写成已完成产品功能。

## 1. Goal / 目标

Phase 4 should turn the experimental kernel runtime into a coherent, bootable system integration baseline. The focus is integration and end-to-end behavior, not adding empty module declarations.

第四阶段应将实验性内核运行时整合为连贯、可启动、可测试的系统基线，重点是端到端行为，而不是新增空目录或空模块声明。

## 2. Workstreams / 工作流

| Workstream | Required implementation | Acceptance evidence |
|---|---|---|
| Device discovery | PCI configuration access, bus/device/function enumeration, resource validation and driver binding contract | Host tests with a fake config-space backend; QEMU device enumeration log |
| Storage stack | Block-device lifecycle, partition bounds checks, read/write error handling and a safe mount flow | Fault-injected host tests; QEMU disk I/O and filesystem persistence test |
| Filesystem integration | VFS mount lifecycle, RAMFS and QFS namespace behavior, crash recovery and read-only fallback | Host crash-consistency suite and persistent QEMU disk tests |
| User-space foundation | ELF loading contract, syscall permissions, process/thread lifecycle, init handoff and user-visible error reporting | Multiple user processes, isolation tests and syscall negative tests |
| Service foundation | Service registry, dependency ordering, start/stop/restart state and bounded logging/configuration | Deterministic service lifecycle tests and boot integration |
| QBoot product path | Project-owned BIOS/UEFI selection, configuration, boot entries, recovery entry and verified kernel handoff | BIOS and OVMF end-to-end tests; corruption and invalid-config tests |
| Install/recovery | Partition selection, explicit destructive-operation confirmation, install rollback and recovery shell | Disposable-disk integration tests; no writes to host disks |
| Editions | Separate Simplified Chinese and English boot/install/recovery/system strings | Automated untranslated-string checks plus review of both images |
| Release pipeline | Reproducible images, manifests, checksums, SBOM/inventory and CI artifacts | Repeatable clean builds and published evidence bundle |

## 3. Dependency gates / 依赖门槛

1. Do not begin broad user-space integration until Phase 3 process isolation, fault-safe user-copy, syscall validation and task lifecycle have reliable runtime coverage.
2. Do not enable SMP by default until AP startup, per-CPU state, interrupt routing, locking and scheduler interactions have stress tests.
3. Do not mark a storage driver implemented until it passes timeout, partial-transfer, malformed-device and bounds tests.
4. Do not advertise an installer or recovery environment before disposable-disk end-to-end tests pass.
5. Do not mark an architecture supported based on headers or a successful configuration-only QBuild plan.

在 Phase 3 的进程隔离、故障安全用户内存拷贝、系统调用校验和任务生命周期获得可靠运行时证据前，不应大规模接入用户空间。SMP、存储、安装器、恢复环境和架构支持均必须满足各自的运行验收门槛。

## 4. Current evidence boundary / 当前证据边界

The reviewed source snapshot contains an experimental x86_64 BIOS path, an initial x86_64 UEFI application/kernel build path, process/address-space and syscall experiments, a fixed PIT scheduler, basic block/IDE code, VFS/RAMFS/QFS code, and experimental service registries. The repository does not yet contain a complete QBoot manager, AArch64 boot path, production driver model, complete dynamic process/thread manager, SMP AP bring-up, desktop, installer, recovery environment or package manager.

本次审计快照中存在实验性的 x86_64 BIOS 路径、初步 x86_64 UEFI 构建路径、进程/地址空间/系统调用实验、固定 PIT 调度器、基础块设备/IDE 代码、VFS/RAMFS/QFS 代码及实验性服务注册表。仓库尚不具备完整 QBoot 管理器、AArch64 启动路径、生产级驱动模型、完整动态进程/线程管理、SMP AP 启动、桌面、安装器、恢复环境或软件包管理器。

## 5. Phase 4 completion rule / 第四阶段完成规则

Phase 4 is complete only when every required workstream has source implementation, dependency wiring, failure-path tests, clean-build CI, and target-runtime evidence. A plan, interface, directory, README or green host-only suite is insufficient.

只有当所有必需工作流均具备真实源码实现、依赖接线、失败路径测试、干净构建 CI 和目标运行环境证据时，第四阶段才可标记完成。规划文档、接口、目录、README 或仅主机侧测试全绿都不足以验收。

> **Current source audit (2026-12-04):** Status, validation evidence and remaining blockers.

## Implementation progress update / 实现进度更新（2026-12-05）

The current source tree now has more than the initial discovery stub: recursive PCI-to-PCI bridge enumeration, multi-function scanning, I/O/32-bit MMIO/64-bit MMIO BAR probing with restore/error checks, a registered driver ID-match/probe/bind/unbind registry, a legacy-mode PCI IDE matcher, and a block-device registry with active-I/O protection. Host fake-backend tests cover bridge topology, BAR layouts, driver binding and callback identity. QFS IDE persistence testing was previously supplied by the user for the preceding snapshot; it is not evidence for a new PCI-backed storage path.

当前源码已超出最初的 PCI 枚举桩：已增加 PCI-to-PCI Bridge 递归遍历、多功能扫描、I/O/32 位 MMIO/64 位 MMIO BAR 探测与恢复检查、驱动 ID 匹配/探测/绑定/解绑注册表、传统兼容模式 PCI IDE 匹配器，以及带活动 I/O 保护的块设备注册表。主机假配置空间测试覆盖桥接拓扑、BAR 布局、驱动绑定和 remove 回调设备身份。用户此前对旧快照提供的 QFS IDE 持久化结果，不等于本批已完成 PCI 原生存储驱动接入。

Remaining Phase 4 blockers are still substantial: BAR address reservation/allocation and MMIO mapping, PCI interrupt routing/MSI, actual PCI IDE-to-block-device registration, native IDE/AHCI/NVMe/DMA drivers, storage-to-VFS failure/recovery integration, complete QBoot boot-entry and recovery management, installer/recovery tools, and release/remote-CI evidence. See [Batch 3 Implementation Report](../development/PHASE3_PHASE4_BATCH3_COMPLETION_REPORT_CN_EN.md) for the exact evidence boundary.


## Implementation status update — 2026-12-07 / 实现状态更新

This plan is no longer merely proposed: implementation work is in progress. The current source contains ACPI MADT processor-topology discovery; PCI configuration access, multifunction and bridge traversal, BAR probing/restoration and driver match/bind/unbind callbacks; a legacy-compatible PCI IDE matcher; and block-device active-I/O lifecycle protection.

本计划已不再只是提案，相关实现工作正在进行。当前源码包含 ACPI MADT 处理器拓扑发现、PCI 配置访问、多功能设备与桥接遍历、BAR 探测/恢复、驱动匹配/绑定/解绑回调、传统兼容 PCI IDE 匹配器，以及块设备活动 I/O 生命周期保护。

These are foundations, not a complete Phase 4 system integration. BAR resource allocation/reservation and MMIO mapping, PCI interrupt routing/MSI, actual PCI IDE-to-block-device registration, native IDE/AHCI/NVMe/DMA drivers, storage-to-VFS recovery integration, AP startup and per-CPU scheduling, complete QBoot entry/recovery management, installer/recovery tools and release packaging remain open. Phase 4 is not accepted.

这些属于基础设施，不是完整第四阶段系统集成。BAR 资源分配/保留与 MMIO 映射、PCI 中断路由/MSI、PCI IDE 实际注册到块设备层、原生 IDE/AHCI/NVMe/DMA 驱动、存储到 VFS 的恢复集成、AP 启动与每 CPU 调度、完整 QBoot 启动项/恢复管理、安装器/恢复工具和发布打包仍未完成。第四阶段尚未验收。

For the overall Phase 3/4 status and test provenance, see [Phase 3 Closeout Status](../development/PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).

## Implementation status update — 2026-12-14 / 实现状态更新

The legacy-compatible PCI IDE probe now initializes the PIO backend as part of successful PCI driver binding. It declines native-mode or I/O-disabled controllers, attaches at most one controller because the current backend owns fixed primary-channel ports, and only reports a controller as bound after the block devices have registered. Kernel storage initialization now mounts/scans only after this binding path succeeds; direct IDE initialization is retained solely for platforms where PCI configuration access is unavailable.

A host integration test injects PCI configuration space and a memory-backed disk, then verifies PCI binding, block-device registration, MBR partition discovery, QFS mount at `/disk`, and file write/read. This is host-side integration evidence, not proof of real PCI port I/O or persistent QEMU disk behavior. BAR reservation/allocation and MMIO mapping, native IDE/AHCI/NVMe/DMA, PCI interrupt routing, storage recovery fault injection and the other Phase 4 workstreams remain open. Phase 4 is not accepted.

传统兼容模式 PCI IDE 驱动现在会在 PCI 驱动绑定成功时初始化 PIO 后端。它拒绝原生模式或未启用 I/O 空间的控制器；由于当前后端使用固定主通道端口，最多接入一个控制器；仅当块设备注册成功后才报告绑定成功。内核存储初始化现在仅在该绑定路径成功后继续扫描/挂载；只有 PCI 配置空间访问不可用时才保留直接 IDE 初始化回退。

新增主机集成测试通过注入 PCI 配置空间和内存磁盘，验证 PCI 绑定、块设备注册、MBR 分区发现、QFS 挂载至 `/disk` 以及文件读写。这是主机侧集成证据，不能证明真实 PCI 端口 I/O 或 QEMU 磁盘持久化。BAR 保留/分配与 MMIO 映射、原生 IDE/AHCI/NVMe/DMA、PCI 中断路由、存储恢复故障注入以及第四阶段其他工作流仍未完成。第四阶段尚未验收。

## Additional progress — 2026-12-14 / 后续进度

PCI interrupt configuration now includes host-tested MSI and MSI-X capability discovery and programming helpers. The functions validate capability chains, configure 32/64-bit MSI message address/data, disable legacy INTx for MSI-X, and expose MSI-X table/PBA BAR offsets. PCI IDE PIO transfers now retry transient timeout/error cases and use a bounded software channel reset plus a flush retry. These are host-tested foundations, not proof of native IDE/AHCI/NVMe hardware, real PCI interrupt delivery or target-runtime recovery.

PCI resource management now also has a bounded host-tested allocator for I/O, 32-bit MMIO and 64-bit MMIO regions. It provides aligned allocation, reservation conflict detection and exact release. This does not yet program bridge windows, reserve firmware/ACPI regions or map allocated MMIO with page-table attributes.

The x86_64 APIC foundation now encodes INIT assert/deassert as level-triggered, SIPI as edge-triggered, and other IPIs without incorrectly setting the level-assert bit. The host-tested AP startup state machine performs INIT assert, a 10 ms wait, INIT deassert, a 200 us wait, the first SIPI, bounded online polling, an optional second SIPI and timeout return. A low-memory trampoline and AP descriptor/LAPIC initialization are now integrated. BIOS and OVMF UEFI QEMU runs at `-smp 2` and `-smp 4` report every configured CPU online with zero startup failures and verify periodic LAPIC timer delivery on each AP; logs are retained under `build/test-evidence/qemu-smp/`. These runs do not verify external interrupt routing, task scheduling or cross-core synchronization.

The per-CPU local state now tracks runnable-task counts and a released/acquired reschedule-request bit in addition to current task and timer ticks. Host tests verify request/consume, runnable increment/decrement and no-underflow/not-found paths. This is a cross-core signaling foundation only; it is not yet wired to scheduler run queues or delivered through reschedule IPIs.

The scheduler now has a bounded, independently testable per-CPU run-queue primitive with duplicate rejection, FIFO dequeue, locked cross-queue stealing and a concurrent host stress test. It is included in the scheduler module and default test suite, but the existing scheduler still uses shared global task state; the new queues are not yet wired into task creation, blocking/wakeup, timer preemption or process-runtime locking.

调度器新增了有界的每 CPU 运行队列基础组件，支持重复项拒绝、FIFO 出队、加锁的跨队列任务窃取，并提供并发主机压力测试。该组件已接入调度器模块和默认测试，但现有调度器仍使用共享全局任务状态；队列尚未接入任务创建、阻塞/唤醒、定时器抢占或进程运行时锁。

The MADT parser now returns bounded IOAPIC physical-address/GSI-base records and interrupt-source overrides, rejecting malformed polarity/trigger encodings and capacity overflow. Host fixture coverage verifies IOAPIC discovery plus an active-low/level ISA override. Firmware memory mapping, legacy PIC handoff, route programming and live interrupt delivery are still not wired into boot.

QBoot now uses a shared CRC-32-protected 512-byte config format in the BIOS reserved sector (LBA 17) and UEFI ESP file (`EFI/QMJYOS/BOOT.CFG`). Both paths provide a two-second normal/recovery menu and use the persisted default on timeout. Recovery passes a flag to the same kernel, disabling external storage initialization and Ring 3 process launch. This is not a recovery shell or runtime config editor.

The kernel now allocates per-CPU boot and interrupt stacks, loads private GDT/TSS state, builds a shared IDT for APs, and publishes AP online only after local descriptor and xAPIC initialization. LAPIC MMIO is mapped through an uncached page-table alias, including physical addresses above 1 GiB. BIOS and OVMF UEFI QEMU `-smp 2/4` tests pass with every configured CPU online, zero startup failures and per-AP periodic timer ticks; the CI uploads their logs as artifacts. APs remain in an HLT loop with interrupts enabled for the local timer only. Per-CPU scheduling, external AP interrupt routing, cross-CPU reschedule, task migration and TLB shootdown are not implemented or validated. Phase 3 is not accepted. Phase 4 remains in progress.

## AP trampoline infrastructure update / AP trampoline 基础更新

The repository has a low-memory SIPI trampoline, a fixed BSP/AP parameter page carrying CR3, separate boot/RSP0 stacks and LAPIC base, and a C AP entry that registers as offline before loading its private GDT/TSS, the shared IDT, and local xAPIC state. The trampoline fixes the GDTR at physical `0x8020`, the GDT at `0x8028`, and rejects layout drift at assembly time. AP online publication uses release/acquire ordering after initialization and APIC-ID validation.

This remains bring-up infrastructure, not SMP completion evidence. The LAPIC MMIO alias is supervisor-only, uncached, and shared with process address spaces; its 4–5 GiB virtual window is reserved from user mappings. The bounded per-CPU ready queue is still not the authoritative scheduler, and APs currently handle only their periodic local timer while halted. Cross-CPU wake/reschedule IPIs, task ownership/migration, external AP interrupt routing, TLB shootdown and safe address-space reclamation remain open. BIOS and OVMF UEFI QEMU `-smp 2/4` tests prove AP initialization and local timer delivery only; they do not prove simultaneous task execution or multi-core stress safety. Phase 3 remains incomplete.

QBoot 现使用跨固件共享的 CRC-32 保护 512 字节配置格式：BIOS 使用保留扇区 LBA 17，UEFI 使用 ESP 文件 `EFI/QMJYOS/BOOT.CFG`。两条路径均提供两秒 normal/recovery 菜单，超时使用持久化默认项。recovery 将标志传递给同一内核，禁用外部存储初始化和 Ring 3 进程启动；这并不是恢复 Shell 或运行时配置编辑器。

内核现分配每 CPU 启动栈和中断栈，加载独立 GDT/TSS，并为 AP 构造共享 IDT；只有完成本地描述符与 xAPIC 初始化后才发布 AP online。LAPIC MMIO 通过不可缓存页表别名映射，支持高于 1 GiB 的物理地址。BIOS 与 OVMF UEFI 下 QEMU `-smp 2/4` 测试均通过，所有配置 CPU 上线、启动失败数为零，且每个 AP 都实际收到周期 LAPIC 定时器中断；CI 会上传对应日志。AP 目前仅在 HLT 循环中处理中断并更新各自 tick，尚未运行任务。每 CPU 调度、外部 AP 中断路由、跨核 reschedule、任务迁移和 TLB shootdown 尚未实现或验证。Phase 3 尚未验收，Phase 4 仍在进行中。

## AP timer and fixed-vector IPI validation — 2026-12-15 / AP 定时器与固定向量 IPI 验证

The BIOS and OVMF QEMU `-smp 2/4` matrix now requires at least four timer interrupts per AP and checks that each AP's local tick count equals its successful LAPIC EOI count. During that check, BSP local interrupts are disabled and its tick baseline is verified unchanged. A dedicated fixed IPI vector is exercised BSP→each AP, AP→BSP and AP1→AP2 on four CPUs; per-CPU receive counts must match EOI counts. The real serial logs are retained under `build/test-evidence/qemu-smp/` and uploaded by the BIOS and UEFI CI jobs. Current local run logs are documented in [Phase 3 Closeout Status](../development/PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).

These are QEMU interrupt-delivery results, not SMP scheduler acceptance. No task switching is triggered on APs; concurrent task execution, reschedule IPIs, migration, lock-contention stress, TLB shootdown, external device interrupts and physical-hardware verification remain open. Phase 3 is incomplete; Phase 4 is also not accepted.

BIOS 与 OVMF QEMU `-smp 2/4` 矩阵现要求每个 AP 至少收到四次定时器中断，并校验各 AP 的本地 tick 数等于成功 LAPIC EOI 数。检查期间关闭 BSP 本地中断，并确认 BSP tick 基线不变。专用固定向量 IPI 覆盖 BSP→每个 AP、AP→BSP，以及四核时 AP1→AP2；逐 CPU 接收计数必须与 EOI 数一致。真实串口日志保存在 `build/test-evidence/qemu-smp/`，并由 BIOS/UEFI CI 工作流上传。本地运行日志清单见[第三阶段收尾状态](../development/PHASE3_CLOSEOUT_2026-12-07_CN_EN.md)。

这些是 QEMU 中断投递结果，不代表 SMP 调度验收。AP 上没有触发任务切换；多任务并发执行、reschedule IPI、迁移、锁竞争压力、TLB shootdown、设备外部中断和真实硬件验证仍未完成。Phase 3 未完成，Phase 4 也未验收。
