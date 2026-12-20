# qmjyOS Phase 3 Closeout Status / 第三阶段收尾状态

**Status date:** 2026-12-15
**Source basis:** Uploaded `qmjyOS-phase3-source.tar.gz` plus the developer's later Termux validation reports in this conversation.
**Acceptance status:** Phase 1 and Phase 2 are accepted. Phase 3 runtime validation has passed on the reported x86_64 BIOS and UEFI QEMU paths; formal Phase 3 acceptance remains pending the explicitly listed scope gates. Phase 4 implementation is in progress and is not accepted.

本文档是当前阶段状态的权威入口。较早文档中的状态描述保留为当时记录，不应覆盖本文件及其后续更新。主机测试、模拟器运行、构建检查和真实硬件验收是不同证据类型，不能互相替代。

## 1. Phase status / 阶段状态

| Phase | Current status | Evidence boundary |
|---|---|---|
| Phase 1 — System foundation | **Accepted / 已验收** | Existing Phase 1 completion record. |
| Phase 2 — Kernel infrastructure | **Accepted / 已验收** | Kernel foundation, memory, paging, heap, interfaces and supporting tests were accepted before this closeout. |
| Phase 3 — Runtime integration and hardening | **Partial SMP runtime validation passed; formal acceptance pending / 部分 SMP 运行时验证通过；正式验收待完成** | BIOS and UEFI QEMU `-smp 2/4` now verify AP initialization, repeated per-AP LAPIC timer interrupts with matching EOI counts, unchanged BSP timer ticks during the timer check, and fixed-vector BSP↔AP plus four-CPU AP→AP IPI delivery. SMP scheduling, migration, TLB shootdown and stress gates remain open. |
| Phase 4 — System integration | **In progress / 实施中** | PCI discovery/driver binding foundations, ACPI MADT topology discovery and block-device lifecycle hardening exist. They are not a complete device/storage integration. |

## 2. Phase 3 validation reported on 2026-12-07 / 第三阶段验证记录

### Host-side regression

The uploaded source snapshot's QBuild default host-test set contains 24 targets. The isolated review run reported **24/24 PASS**. The targets cover QBuild, physical memory, paging, heap, VFS, RAMFS, QFS, public interfaces, kernel foundations, ELF64, process/runtime, scheduler address-space handling, thread lifecycle, block-device lifecycle, user-access fault handling, syscall ABI, SMP primitives, ACPI MADT parsing, scheduler policy, usercopy source contracts, PCI fake-backend tests, QBoot source contracts and services.

`tools/ci/check_sources.sh` passed syntax checks for 35 shell entry points and 50 Python files. `tools/ci/check_docs.py` passed for 51 Markdown files and 80 repository-local links. `python3 tools/qbuild/module_plan.py --check` passed with 59 modules, 26 source mappings and 21 planned modules.

### BIOS and UEFI QEMU runtime

The developer reported fresh Termux BIOS and UEFI runs on 2026-12-07 with the following required runtime markers:

- Recoverable supervisor page-fault user-copy fixup passed.
- Physical page allocator initialized from the relevant BIOS/UEFI boot memory map.
- Ring 3 basic privilege transition and user-process task setup passed.
- Private PML4 and USER/RW/NX user stacks validated; private CR3 activated before CPL3 entry.
- Checked `write` syscall through user-copy passed.
- PIT preemption originating in CPL3 using the dedicated per-task TSS.RSP0 stack passed.
- ELF process exit and page reclamation passed.
- Scheduler initialized with two kernel tasks, eight user task slots and an idle context; task A and task B both ran.

The reported log locations were:

- `build/test-evidence/qemu-boot/serial-20261207-012119-5534.log`
- `build/test-evidence/qboot-uefi/serial-20261207-012154-5769.log`

These raw logs were on the developer's Termux workspace and were not included in the uploaded source archive. This report records the developer-reported results; it does not claim that this review container replayed QEMU.

### Sanitizers and QFS persistence

The developer reported the host regression suite and the standalone `tools/ci/run_host_sanitizers.sh` passing under ASan/UBSan on 2026-12-07. The sanitizer evidence log was reported at:

`build/test-evidence/host-sanitizers/run-20261207-012054-4737.log`

The isolated review also reran `bash tools/qfs/run_crash_tests.sh` successfully after correcting its host-test spinlock define and a no-flush test fixture that omitted the required write callback. The redo-journal matrix passed 27 create, 29 write, 29 remove, 43 format and 15 recovery-replay injected persistence boundaries. The developer separately reported `tools/qboot/test_qfs_ide.sh` passing, including format/write/read/flush and persistence after an independent QEMU restart. This verifies the tested legacy IDE/QFS path; it does **not** prove that the newer PCI IDE matcher is wired into the block-device registry.

## 3. CI coverage / CI 覆盖

`.github/workflows/c-cpp.yml` is expected to enforce the following on GitHub Actions:

1. Shell and Python syntax validation.
2. Markdown UTF-8, fenced-code and local-link validation.
3. QBuild BIOS/UEFI configuration and dependency-plan checks; explicit rejection of unsupported AArch64 targets.
4. Complete QBuild host regression targets.
5. ASan/UBSan host tests.
6. QFS crash-consistency fault-injection tests.
7. BIOS QEMU boot, Ring 3 and scheduler runtime markers, plus QFS IDE persistence.
8. UEFI OVMF boot and corresponding runtime markers.
9. Upload of kernel images, test reports and serial evidence as workflow artifacts.

A successful local run or a previous GitHub Actions run does not prove that the latest uploaded source has passed remote CI. A new GitHub Actions run on the commit containing this snapshot is still required. Its run URL and artifact set should be added here after completion.

## 4. Remaining Phase 3 gates / 第三阶段剩余门槛

The 2026-12-07 BIOS/UEFI runtime results validate the current single-core runtime path. They do not establish:

- Real-firmware/QEMU AP startup failure and partial-offline scenarios beyond the successful 2/4 CPU matrix; physical-hardware startup validation.
- External IOAPIC/device interrupt routing and calibrated timer behavior; current AP LAPIC timer/EOI evidence covers periodic local interrupts in QEMU only.
- Per-CPU scheduler state, cross-core wakeups, SMP-safe scheduling and cross-core stress testing.
- A production-grade userspace thread/clone ABI or complete concurrent process lifecycle semantics.
- Comprehensive user exception recovery, broad syscall authorization and a completed security audit.
- Physical-hardware compatibility beyond the QEMU/OVMF configurations exercised.

Do not mark SMP as complete based only on host tests of spinlocks, ACPI MADT parsing or topology discovery. The 2026-12-15 QEMU evidence below advances AP startup/timer/IPI validation but does not satisfy the remaining scheduler and cross-core synchronization gates.

## 5. Phase 4 boundaries / 第四阶段边界

The source snapshot includes PCI configuration access, bridge traversal, BAR probing/restoration, driver match/bind/unbind callbacks, a legacy-compatible PCI IDE matcher, ACPI MADT topology discovery and active-I/O protection in the block-device registry.

Still outstanding are PCI BAR resource reservation and MMIO mapping, PCI interrupt routing/MSI, actual PCI IDE-to-block-device registration, native IDE/AHCI/NVMe and DMA backends, storage-to-VFS failure/recovery integration, complete QBoot boot-entry/recovery management, installer/recovery tooling and release packaging.

## Status update — 2026-12-14 / 状态更新

The PCI IDE-to-block-device-to-QFS source path now has a host integration test: compatible PCI IDE binding invokes an attach callback, registers a block device, discovers an MBR partition, mounts QFS and performs a VFS file write/read. This supersedes only the statement above that PCI IDE registration is absent. It does not supply PCI/QEMU hardware evidence, BAR resource allocation, MMIO mapping, native storage drivers or storage fault-recovery validation; all remaining Phase 4 gates still apply.

PCI IDE 到块设备再到 QFS 的源码路径现在有主机集成测试：兼容模式 PCI IDE 绑定会调用 attach 回调、注册块设备、发现 MBR 分区、挂载 QFS 并执行 VFS 文件读写。本补充仅覆盖上文“尚无 PCI IDE 块设备注册”的描述；它不构成 PCI/QEMU 硬件证据，也未实现 BAR 资源分配、MMIO 映射、原生存储驱动或存储故障恢复验证。第四阶段的其他未完成门槛仍全部适用。

## QBoot and SMP follow-up — 2026-12-14

QBoot now has a shared checksummed config record for BIOS LBA 17 and the UEFI ESP file `EFI/QMJYOS/BOOT.CFG`, with two-second normal/recovery selection and a safe-mode flag into the kernel. Safe mode skips external storage startup and Ring 3 process launch; there is no recovery shell or runtime config editor.

The BSP now owns a per-CPU GDT/TSS and boot stack. The AP bring-up and local APIC timer/IPI progress is recorded in the 2026-12-15 update below; per-CPU scheduling and SMP-safe process runtime are still absent, so SMP task scheduling remains disabled.

## AP timer and fixed-vector IPI validation — 2026-12-15 / AP 定时器与固定向量 IPI 验证

The BIOS and OVMF QEMU matrix (`-smp 2` and `-smp 4`) passed using the current `tools/qemu_smp_bringup_test.sh`. Every AP delivered at least four periodic LAPIC timer interrupts; its local tick and post-EOI counts matched. BSP interrupts were disabled while capturing the BSP tick baseline, and its tick remained unchanged during AP timer validation. Fixed-vector IPI tests then passed BSP→each AP, AP→BSP, and (with four CPUs) AP1→AP2. Every logged receiver had matching receive/EOI counts, and each AP had an independent receive counter.

Fresh serial evidence from this run is retained locally at:

- BIOS `-smp 2`: `build/test-evidence/qemu-smp/bios-2/serial-20261215-final.log`
- BIOS `-smp 4`: `build/test-evidence/qemu-smp/bios-4/serial-20261215-final.log`
- UEFI `-smp 2`: `build/test-evidence/qemu-smp/uefi-2/serial-20261215-final.log`
- UEFI `-smp 4`: `build/test-evidence/qemu-smp/uefi-4/serial-20261215-final.log`

The test script retains these logs and the CI workflow uploads `build/test-evidence/qemu-smp/**`. The targeted LAPIC, SMP primitives and AP-startup host tests and BIOS/UEFI kernel builds passed. These results validate repeated local AP timer delivery and fixed-vector communication only; they do not prove calibrated timer frequency, external IOAPIC/device interrupts, concurrent task execution, scheduler integration, task migration, lock-contention safety, TLB shootdown or physical-hardware behavior. APs still do not enter the global scheduler. Phase 3 remains incomplete and is not accepted.

BIOS 与 OVMF QEMU `-smp 2/4` 矩阵通过当前 `tools/qemu_smp_bringup_test.sh` 验收。每个 AP 都实际收到至少四次周期 LAPIC 定时器中断，逐 CPU tick 数与成功 EOI 数相等。定时器检查期间关闭 BSP 本地中断并记录基线，确认 AP 定时器没有改变 BSP tick。随后固定向量 IPI 测试通过：BSP→每个 AP、AP→BSP，以及四核时的 AP1→AP2。每个接收端日志中的接收数与 EOI 数一致，各 AP 使用独立接收计数器。

本次串口原始证据保存在本地 `build/test-evidence/qemu-smp/` 下，文件名见上方英文列表。测试脚本保留这些日志，CI 工作流上传 `build/test-evidence/qemu-smp/**`。LAPIC、SMP primitives、AP startup 定向主机测试以及 BIOS/UEFI 内核构建均通过。以上仅验证 AP 本地重复定时器中断和固定向量通信，不证明定时器频率校准、IOAPIC/设备外部中断、多任务并发执行、调度器接入、任务迁移、锁竞争安全、TLB shootdown 或真实硬件行为。AP 仍未进入全局调度器。Phase 3 仍未完成、未验收。

## 6. Source archive and repository handling / 源码包与仓库处理

The uploaded archive does not contain `.git` or the `build/` evidence directory. It therefore cannot provide a commit diff or carry the raw runtime logs. The archive also contains historical Phase 2/3 packages and repair scripts; these should remain clearly historical and must not be blindly staged as current Phase 3 deliverables.

Before pushing, stage only reviewed source, tests, CI and maintained documentation. Exclude generated binaries, local build evidence unless deliberately published as release artifacts, backup files (`*.bak-*`, `*.before-*`), temporary repair scripts, nested package snapshots, and stray zero-byte shell-token files. Preserve the user's existing Git history and unrelated worktree changes.

## Scheduler SMP core and PCI MMIO/INTx update — 2026-12-17 / 调度器 SMP 基础与 PCI MMIO/INTx 更新

A per-CPU scheduler state layer now exists in `sched/core/sched_cpu.[ch]`: each logical CPU owns its run queue, current task, idle task and pending-reschedule flag. Task state transitions, ready-queue ownership and thread slot claims are taken under a table spinlock; `struct task` gained `home_cpu`; `task_migrate()` moves only ready or blocked tasks; wakeups enqueue on the owner CPU and request a reschedule. A new fixed reschedule vector (`0xF2`) plus `qm_ap_send_fixed_ipi()` deliver cross-core wakeups, and `task_start_ap_scheduler()` gives an AP its own idle context and scheduler loop.

AP scheduling stays **disabled** by default (`QMjy_SMP_SCHED_ENABLED = 0`); the validated single-core path and the AP timer/IPI test path are unchanged when the flag is off. Host evidence for this work is `test-smp-scheduler` (per-CPU isolation, reschedule accounting, affinity/migration rules, two-CPU enqueue stress). No QEMU/OVMF run and no kernel build were produced for it, so the Phase 3 scheduler gates below remain open.

调度器现在具备每 CPU 状态层、任务表锁、亲和性与迁移、跨核唤醒及重调度 IPI、AP 调度入口；AP 调度默认关闭，单核已验证路径行为不变。对应主机测试为 `test-smp-scheduler`。本次未产生 QEMU/OVMF 运行与内核构建证据，因此第三阶段调度相关门槛仍未关闭。

Phase 4 gained a PCI BAR-to-MMIO mapping layer (`drivers/pci/pci_mmio.[ch]`, including page-aligned size rounding and reference counting) and INTx swizzle/IOAPIC routing (`drivers/pci/pci_intx.[ch]`), with host evidence in `test-pci-mmio-intx`. ACPI `_PRT` parsing, driver integration, AHCI/NVMe and DMA backends remain outstanding.

第四阶段新增 PCI BAR 到 MMIO 映射层（含页对齐尺寸计算与引用计数）与 INTx 旋转及 IOAPIC 路由，主机测试为 `test-pci-mmio-intx`。ACPI `_PRT` 解析、驱动接入、AHCI/NVMe 与 DMA 后端仍未完成。

Details and the evidence boundary are recorded in `docs/development/PHASE3_SMP_SCHED_AND_PHASE4_PCI_2026-12-17_CN_EN.md`.
