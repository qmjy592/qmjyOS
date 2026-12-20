> **Historical batch report (2026-12-05):** The target-runtime limitation below describes the environment at that time. Later developer-reported BIOS and UEFI QEMU results are recorded in [Phase 3 Closeout Status](PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).

# qmjyOS Phase 3/4 Batch 3 Implementation Report / 第三、四阶段第三批实现报告

**Date:** 2026-12-05
**Source:** Uploaded full workspace snapshot, updated in an isolated working copy.
**Acceptance:** Phase 3 and Phase 4 are still experimental and are **not formally accepted**.

本文记录本批新增源码、接口接线和可复现验证。它区分主机测试、固件/内核构建和目标机运行证据，不把其中一种替代另一种。

## 1. Phase 3 implementation / 第三阶段实现

### Process runtime and user isolation

- Added parent-child process association and a bounded wait syscall (`QM_SYSCALL_WAIT`). A parent can wait only for its own child; exit status is copied through validated user memory.
- Added user-context validation for executable user RIP, writable user RSP and restricted RFLAGS. Added `copy_to_user` path and host paging fakes for both copy directions.
- CPL3 synchronous exceptions are routed to the current process runtime and converted into process exit status; supervisor/kernel exceptions retain the kernel-fatal path.
- Host tests cover parent/child wait, ownership denial, exit status, usercopy permissions, bad user context and user-exception termination.

### Kernel thread lifecycle

New sources:

- `sched/core/thread_manager.c`
- `sched/core/thread_manager.h`
- `tests/kernel/thread_lifecycle_test.c`

The manager provides bounded kernel-process and kernel-thread registries, dynamic scheduler task creation, thread exit status, one-joiner semantics, try-join/join, scheduler block/wake/yield wrappers and record reclamation. It is wired into the public task API and the scheduler trampoline. The current manager is a kernel-thread facility; it does not yet implement a full userspace pthread/clone ABI or shared-address-space thread model.

### CPL3 preemption observation

The x86_64 IRQ entry now passes the interrupted CS to the PIT handler. The scheduler records a CPL3-origin timer preemption only after the user task has actually been switched away and resumed on its own interrupt/RSP0 stack. The Ring 3 smoke program holds CPL3 execution long enough to exercise the timer path and then exercises yield/sleep. BIOS/UEFI/QEMU boot scripts require the new serial marker.

This is a new runtime assertion, not a claim that it passed on physical hardware in this container. The container used for this work did not provide `qemu-system-x86_64`; target boot tests must be rerun against this exact archive.

### ACPI processor topology discovery

New sources:

- `arch/x86_64/smp/acpi_madt.c`
- `arch/x86_64/smp/acpi_madt.h`
- `tests/kernel/acpi_madt_test.c`

The parser checks RSDP v1/v2 checksums, RSDT/XSDT signature/length/checksum, MADT bounds and subtable sizes; it reports enabled/online-capable xAPIC and x2APIC processors, IOAPIC count and Local APIC address override through caller-provided physical mapping and visit callbacks. It is mapped into the SMP module and CI targets.

**Boundary:** the parser discovers firmware topology only. This batch does not implement the AP INIT/SIPI trampoline, per-AP GDT/TSS/IST initialization, APIC interrupt controller setup, per-CPU scheduler activation or cross-CPU stress testing. SMP remains disabled/not accepted.

## 2. Phase 4 implementation / 第四阶段实现

### PCI topology, resources and drivers

`drivers/pci/pci.c` and `include/qmjy/pci.h` now include:

- conventional PCI configuration mechanism #1 access on x86;
- multifunction function scanning and recursive PCI-to-PCI bridge secondary-bus traversal with visited-bus/depth and bus-number validation;
- BAR probing for I/O, 32-bit MMIO and 64-bit MMIO BARs, alignment/size/overflow validation, command-register disable/restore and BAR-value restoration error reporting;
- driver ID matching, probe/bind, binding lookup and remove/unbind callbacks with the complete discovered device descriptor retained for removal.

`drivers/storage/pci_ide.c` and `.h` add a legacy-compatibility IDE PCI matcher/binding path. Native-mode devices are deliberately declined because the present PIO backend only uses compatibility-mode legacy ports.

**Boundary:** BAR discovery is not a physical resource allocator, MMIO mapper or conflict-resolving allocator. The current PCI IDE matcher does not yet construct and register a complete PCI-driven block device; the existing legacy IDE/QFS path remains separate. AHCI/NVMe, PCI interrupt routing/MSI, bus mastering/DMA and real device transfer tests remain outstanding.

### Block device lifecycle

`drivers/block/block.c` now protects the registry with an IRQ-safe spinlock, snapshots callbacks before invoking drivers outside the lock, tracks active I/O callbacks and rejects unregister while operations are in flight. This avoids invoking a callback while holding the registry lock and prevents a concurrent unregister from clearing an active device record. The host test exercises unregister-from-read returning `QM_ERR_BUSY`.

## 3. Build and validation / 构建与验证

The following checks completed in the isolated Linux build environment on 2026-12-05:

- `bash build/phase3-phase4-closeout/run_host_regression.sh`: **20 PASS, 0 FAIL**. This includes source checks and the ASan/UBSan run.
- Standalone tests include thread lifecycle, process runtime/wait/user exception, block device active-operation lifetime, PCI bridge/BAR/driver binding, ACPI MADT parser and scheduler address-space tests.
- `python3 tools/qbuild/module_plan.py --check`: PASS; module config, dependencies, source mapping and object mapping valid.
- `python3 tools/ci/check_docs.py`: PASS at the time of the run; documentation must be checked again after later documentation edits.
- Forced freestanding `kernel64.elf`/`kernel64.bin` build: PASS, including `acpi_madt.c` and the new driver/runtime sources.
- Forced `kernel64-uefi.elf`, EFI PE application and ESP copy build: PASS; PE and ELF PT_LOAD layout checks PASS.
- Forced `kernel.elf` Multiboot build and BIOS image assembly: PASS; QBoot image layout, stage sizes and CRC checks PASS.

This Linux container did not have `qemu-system-x86_64`, so no BIOS, OVMF, Multiboot, CPL3 preemption, PCI hardware or QFS IDE runtime test was executed against the newly modified source snapshot. The user's previously supplied Termux runtime PASS logs predate this batch's source changes and must not be represented as runtime proof for this archive.

## 4. Remaining gates / 尚未完成的验收项

### Phase 3

1. AP startup via INIT/SIPI and low-memory trampoline, AP stack/TSS/GDT/IDT setup.
2. Local APIC timer/EOI and IOAPIC routing; migration from legacy PIC assumptions.
3. Per-CPU scheduler state, runnable queues or defined global queue locking, cross-core wakeups and SMP stress tests.
4. Full user-process reaping under concurrent parent/child exit, timeouts/cancellation and resource-pressure tests; complete userspace thread/clone semantics are not present.
5. Confirm CPL3 interrupt-stack preemption marker on BIOS, OVMF and Multiboot runtime after applying this source batch.

### Phase 4

1. PCI BAR region allocation/reservation and safe MMIO mapping; conflict checks across devices and bridge windows.
2. Real PCI IDE channel registration into the block-device layer; native IDE, AHCI/NVMe and DMA-capable storage backends.
3. PCI MSI/MSI-X and IOAPIC interrupt binding; driver reset/timeout/hotplug and failure recovery.
4. QFS mount/crash-recovery contract and storage-driver-to-VFS integration under fault injection.
5. QBoot boot-entry manager/configuration/recovery handoff, installer/recovery tools and disposable-disk end-to-end tests.
6. Userspace init/services integration, installer and release pipeline, followed by clean remote GitHub Actions evidence.

Until these gates have implementation and target-runtime evidence, Phase 3 and Phase 4 remain in progress. This report does not mark either phase accepted.

## Follow-up integration update — 2026-12-14 / 后续集成更新

The PCI IDE binding gap recorded above has a first host-tested integration slice. A successful legacy-compatible PCI IDE probe now invokes the backend attach callback, and the hardware path uses that callback to initialize the existing primary-channel PIO driver. The kernel no longer initializes that driver unconditionally after enumeration; it proceeds to MBR/QFS only when a supported controller has registered block devices, retaining direct PIO fallback only when PCI configuration access is unavailable.

`make HOST_CC=gcc test-pci-ide-qfs` passed in this environment. Its fake PCI configuration and memory-backed disk exercised attach/bind, block registration, MBR scan, QFS mount and VFS file write/read. `make HOST_CC=gcc test-pci` and `python3 tools/qbuild/module_plan.py --check` also passed. `clang` and QEMU are unavailable in this container, so no freestanding build or hardware/runtime claim is made for this update.

The integration deliberately supports only one legacy-compatible controller using fixed primary-channel ports. Native-mode controllers, BAR allocation/reservation, MMIO mapping, native IDE/AHCI/NVMe/DMA and hardware persistence tests remain unimplemented. This does not complete the Phase 4 storage workstream or Phase 4 as a whole.

上文记录的 PCI IDE 绑定缺口现已补上首个经过主机测试的集成切片。传统兼容模式 PCI IDE 探测成功后会调用后端 attach；硬件路径通过该回调初始化现有主通道 PIO 驱动。内核不再在 PCI 枚举后无条件初始化该驱动；只有支持的控制器完成块设备注册后才继续 MBR/QFS 流程。仅在 PCI 配置空间访问不可用时保留直接 PIO 回退。

本环境中 `make HOST_CC=gcc test-pci-ide-qfs` 通过。假 PCI 配置和内存磁盘测试覆盖 attach/绑定、块设备注册、MBR 扫描、QFS 挂载及 VFS 文件读写；`make HOST_CC=gcc test-pci` 和 `python3 tools/qbuild/module_plan.py --check` 也通过。本容器没有 `clang` 或 QEMU，因此本次不声称完成 freestanding 构建或硬件/运行时验证。

该集成刻意仅支持一个使用固定主通道端口的传统兼容控制器。原生模式控制器、BAR 分配/保留、MMIO 映射、原生 IDE/AHCI/NVMe/DMA 以及硬件持久化测试仍未实现。此改动不代表第四阶段存储工作流或整个第四阶段已完成。

## QBoot and SMP update — 2026-12-14

QBoot now shares a CRC-32-protected config sector/file between BIOS and UEFI, presents a bounded normal/recovery menu and passes recovery mode into the kernel. Safe mode omits external storage and Ring 3 process startup. A recovery shell and runtime configuration editor are not implemented.

Per-CPU boot stacks and GDT/TSS tables are initialized for the BSP, with per-CPU descriptor initialization groundwork for APs. AP startup, APIC timer setup, per-CPU scheduler state, SMP-safe process runtime and cross-core stress tests remain missing. SMP stays disabled. Host codec/descriptor checks and GNU assembly/image-layout checks pass; firmware builds and runtime tests could not run because Clang, LLD and QEMU are unavailable.
