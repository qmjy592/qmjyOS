# qmjyOS Phase 3/4 Execution Log / 第三、四阶段执行记录

**Execution started:** 2026-12-04
**Source baseline:** `qmjyOS-full-source.tar.gz` overlaid with `qmjyOS-updated-source-20261204.tar.gz`
**Acceptance status:** Phase 3 and Phase 4 remain incomplete.

本文档记录实际源码变更和可复现验证，不把计划、目录、接口或单次构建等同于功能完成。

## Batch 1 — Scheduler critical-section protection / 调度器临界区保护

### Change

The x86_64 scheduler shares task-table state with the PIT timer interrupt handler. Voluntary yield, block, sleep, wake, user-task configuration and task teardown previously modified scheduler state without consistently preventing a local timer interrupt from observing a partially updated transition.

`sched/core/task.c` now saves RFLAGS and disables local interrupts around those single-CPU state transitions. Voluntary context switches restore the calling task's prior IF state only when that task resumes. A task that exits keeps interrupts disabled while its resources and task state are torn down. User-process configuration now rejects a second live task owner for the same process ID. Host tests compile the interrupt helpers as no-ops so they never execute privileged instructions, and scheduler tests verify duplicate process ownership is rejected.

该改动只解决当前单 CPU 执行路径上的本地中断重入问题，**不是 SMP 锁**。在 AP 启动、每 CPU 调度器和跨 CPU 同步完成前，不得据此启用 SMP。

### Validation

- Scheduler address-space, block/wake and PIT quantum host test: PASS.
- Round-robin scheduler policy host test: PASS.
- Process runtime host test: PASS.
- User-access fault host test: PASS.
- Full host regression suite after scheduler critical-section changes and PCI test integration: PASS.
- ASan/UBSan host suite after scheduler critical-section changes and PCI test integration: PASS.
- Maintained shell/Python source checks: PASS.
- Markdown and local-link checks: PASS.
- Forced BIOS QBoot build: PASS.
- Forced UEFI PE/COFF and ELF64 layout build: PASS.

The scheduler-focused host tests were rerun after the final task-exit guard and passed. BIOS/UEFI QEMU runtime tests were not run in this review container; the developer separately reported successful Termux BIOS and UEFI runtime tests on 2026-12-04. Those user-run logs remain external evidence and are not reproduced by this source archive.

### Remaining Phase 3 gates

- Real CPL3 PIT-preemption and per-task interrupt-stack stress tests.
- Dynamic process and thread creation, termination, wait/join and resource reclamation under concurrency.
- User exception containment and negative syscall authorization tests across multiple processes.
- SMP AP startup, per-CPU scheduler state, interrupt routing, locks and stress validation.
- A clean BIOS/UEFI CI run against the exact updated source tree.

## Batch 2 — PCI configuration-space discovery / PCI 配置空间枚举

### Change

Added `include/qmjy/pci.h` and `drivers/pci/pci.c` with an injectable 32-bit configuration-space backend, validated bus/device/function/offset access, conventional PCI bus scanning, multifunction-device handling, decoded vendor/device/command/status/class/header fields, callback cancellation and a bare-metal x86 mechanism-#1 CF8/CFC backend. The PCI source is now mapped by QBuild and has a deterministic host test. `DRIVER_PCI` is marked `experimental`, not `implemented`: the host fake-backend contract is tested, but QEMU hardware enumeration, bridge/resource handling and driver binding are not complete.

新增 PCI 配置空间读取与枚举基础，并以假配置空间后端测试单功能/多功能设备、空设备、设备字段解析和回调中止行为。该批次尚未实现 PCI 桥总线拓扑遍历、BAR 资源分配、设备驱动绑定或真实硬件运行验收。

### Validation

- PCI fake-backend enumeration test: PASS.
- Freestanding x86_64 PCI object compilation: PASS.
- QBuild selected-module preflight and `DRIVER_PCI` object build: PASS.
- PCI source is included in the QBuild module source map; module remains optional and experimental.
- Hardware CF8/CFC enumeration on QEMU: runtime validation pending.

### Phase 4 execution order

Broad user-space integration remains gated on the Phase 3 runtime contracts. Next PCI work is bridge topology and BAR resource validation, followed by binding the discovered storage controller to the block-device lifecycle. Persistent filesystem integration, service boot integration, installer/recovery, editions and release packaging remain later gates.

## Batch 3 — Process/thread lifecycle, CPL3 preemption instrumentation, ACPI and device binding / 第三批：进程线程生命周期、CPL3 抢占观测、ACPI 与设备绑定

**Date:** 2026-12-05. Detailed implementation inventory, source paths, test results and remaining gates are recorded in [Batch 3 Implementation Report](PHASE3_PHASE4_BATCH3_COMPLETION_REPORT_CN_EN.md).

This batch adds a bounded kernel thread manager and parent-child process wait path; user context validation, copy-to-user and CPL3 exception-to-process-exit routing; a CS-aware PIT IRQ path with a serial assertion for a CPL3-origin timer preemption; and an ACPI RSDP/RSDT/XSDT/MADT parser for xAPIC/x2APIC/IOAPIC topology discovery. It also expands PCI scanning through validated bridges, probes and restores I/O/MMIO BARs, adds driver match/bind/unbind callbacks, adds a legacy-compatible PCI IDE matcher, and makes block-device unregister respect active I/O references.

**Validation on this source batch:** 20 host regression targets passed, 0 failed, including ASan/UBSan and source checks. Fresh BIOS kernel/image, UEFI kernel/EFI/ESP and Multiboot kernel builds passed, including PE/ELF layout checks. This container had no QEMU executable; target runtime boot and the new CPL3 preemption serial assertion remain pending against this exact source tree. AP startup and complete PCI resource allocation/storage-driver integration are not implemented; neither phase is formally accepted.


## Batch 4 — Phase 3 runtime closeout evidence and Phase 4 integration status / 第四批：第三阶段运行时收尾证据与第四阶段集成状态

**Date:** 2026-12-07
**Evidence source:** Developer-reported Termux runs and isolated host-side review of the uploaded source archive.

The developer reported fresh BIOS and UEFI QEMU runs passing the recoverable user-copy fault-fixup, private address-space/USER-RW-NX stack setup, CPL3 entry, checked write syscall, CPL3-origin PIT preemption on the dedicated TSS.RSP0 stack, process exit/page reclamation and two-task scheduler progress markers. The reported serial logs are retained locally at `build/test-evidence/qemu-boot/serial-20261207-012119-5534.log` and `build/test-evidence/qboot-uefi/serial-20261207-012154-5769.log`; they were not included in the source archive.

The uploaded source snapshot's default QBuild host-test set passed 24/24 in the isolated review run. Documentation validation passed for 51 Markdown files and 80 local links; source syntax validation passed for 35 shell entry points and 50 Python files; QBuild module-plan validation passed (59 modules, 26 source mappings, 21 planned modules). The isolated review reran `tools/qfs/run_crash_tests.sh` after fixing two test-harness defects: the host build now defines `QM_SPINLOCK_HOST_TEST`, and the no-flush test device supplies the required write callback while intentionally omitting flush. The QFS persistence test and redo-journal matrix then passed (27 create, 29 write, 29 remove, 43 format and 15 recovery-replay injected boundaries). The developer separately reported ASan/UBSan and QFS IDE persistence tests passing in Termux, including data survival across an independent QEMU restart.

**Evidence boundary:** the review container could not independently replay the Termux BIOS/UEFI logs. Its ASan runtime also could not reserve Shadow Memory in one attempt, so that attempt is an environment limitation, not a source-test PASS. The developer-reported Termux sanitizer PASS is recorded separately. A fresh GitHub Actions run against the final pushed commit remains required.

Phase 3 runtime validation is therefore recorded as passed for the tested single-core BIOS/UEFI QEMU paths, while formal phase acceptance remains pending the SMP/AP-startup, broader concurrent lifecycle and security gates. Phase 4 work is in progress: ACPI MADT topology discovery, PCI bridge/BAR discovery and driver binding foundations, and block-device active-I/O lifetime protection are present; complete PCI resource allocation, PCI-backed storage registration, APIC routing, AP startup, installer/recovery and full QBoot management remain outstanding.

See [Phase 3 Closeout Status](PHASE3_CLOSEOUT_2026-12-07_CN_EN.md) for the authoritative test matrix and boundaries.
