# qmjyOS Phase 2 + Phase 3 integration package

## Base and intent

This package targets GitHub `qmjy592/qmjyOS` branch `main`, base commit:

`b51644cd0c708cac55eecd0b5ba52e04043fbabc`

It builds on the already-applied Foundation, MM_HEAP, BIOS NXE, QFS/MBR, QBuild and Phase 13 storage repairs. It does not rerun the old v3 installers. The new installer performs exact source-anchor checks, writes backups, stages files beside their targets, and uses atomic replacement.

## Phase 2 integration added here

1. A bounded Multiboot v1 adapter constructs the versioned `qm_boot_info_t` record from the existing BIOS bootstrap handoff. It validates the memory map records, range arithmetic, overlaps, capacity and unsupported loaded modules. The resulting memory-map array is kept in kernel storage whose physical address is passed explicitly.
2. `arch/x86_64/boot/entry64.S` installs an early exception IDT after `.bss` clearing and before calling `main`. Its selector is explicitly `0x08`, matching the actual Multiboot bootstrap GDT and the kernel GDT; no obsolete `0x18` assumption is made. The exception stub passes vector, error code, RIP, CS and RFLAGS using the x86_64 SysV argument registers. The panic reporter writes to debugcon first and only mirrors to COM1 after `serial_init`.
3. `kernel/core/main.c` registers ordered callbacks with the existing namespaced kernel init registry. Boot diagnostics, GDT/TSS/IDT/PIC/PIT, physical memory, bounded heap, paging self-test, VFS/RAMFS, syscall registration and QFS storage setup are now invoked through ordered init levels.
4. At this package snapshot, Ring 3 exit was routed through `qm_syscall_dispatch()`; the later 2026-11-21 runtime adds test echo/exit dispatch and private address-space activation (see the update section below).

## Phase 3 foundations added here

1. A strict ELF64 x86_64 `ET_EXEC` PT_LOAD loader core. It validates program headers, user virtual range, arithmetic, file/memory sizes, page overlap, entry location, and W^X. Mapping is delegated to platform callbacks. On a mapping failure, previously mapped segments are unwound.
2. A bounded process metadata registry that stores loaded image descriptors and exposes READY → RUNNING → EXITED → REAPED transitions.
3. Host tests cover the ELF loader's BSS zeroing, W^X rejection, overlapping segment rejection and mapping rollback, as well as process metadata transitions.

## Deliberate remaining boundaries

This is a meaningful integration tranche, not a claim that the whole OS is complete:

- The BIOS bootstrap still uses Multiboot v1. The adapter creates Boot Info inside the kernel; the future QBoot manager must construct and pass Boot Info directly according to the final handoff contract.
- The current adapter rejects Multiboot modules. Command-line, ACPI, framebuffer and firmware system-table records are not populated yet.
- The adapter constructs and validates `qm_boot_info_t`, but the current PMM callback still calls the legacy `mm_init_from_multiboot()` parser. A PMM API that consumes the normalized Boot Info memory-region array is not claimed in this tranche.
- At this package snapshot, the ELF loader still needed a process address-space backend; the 2026-11-21 runtime update connects the loader to a private address-space root, user stack setup, CR3 activation and CPL3 entry.
- At this package snapshot, the process registry owned metadata only. The later runtime adds a bounded process runtime and page reclaim, but does not yet provide concurrent multi-process scheduling or complete process/thread management.
- `THREAD` and preemptive scheduling remain planned. The existing scheduler remains two fixed cooperative Ring 0 tasks.
- The later runtime registers test echo and exit handlers and validates syscall trap-frame register mapping. User pointer prevalidation exists, but direct copy remains not fault-safe; production ABI, per-process authorization and complete user fault recovery remain future work.
- IPC, capability and service components remain separately built host-tested foundations; they are not yet launched as user processes.
- `RUNTIME`, `SYSTEM_SERVICES`, `QSHELL`, applications and complete init service launch remain incomplete. Initial x86_64 UEFI is build/OVMF-tested in CI but is not release-ready; AArch64 remains unsupported.
- QFS journal/intent log and crash replay recovery remain outstanding.

## Verification plan

The installer can perform source-anchor, pre-existing-repair, module-map, and shell/Python syntax checks. The package validation pass also compiles the early-entry/exception assembly and its freestanding C helpers where the local toolchain is available. After applying on Termux, run:

```sh
python3 tools/qbuild/module_plan.py --check
make test-kernel-foundation
make test-elf64
make test-process
make test-heap
make test-interfaces
make -j2 all
./tools/qbuild/qbuild test --arch x86_64 --boot bios --jobs 2
```

The final command includes the existing QBoot BIOS, QFS IDE and other tests. The BIOS disk boot and `tools/qemu_boot_test.sh` serial/debugcon evidence is retained under `build/test-evidence/` (QFS IDE evidence remains under its existing `build/phase12-unified/` run directory). These paths avoid `/tmp`/`TMPDIR` and are compatible with the project's Termux constraint. Each run uses a unique ID and refuses to overwrite existing logs. These tests require the relevant Termux tools/QEMU and must be reported from their real output. This package itself does not claim a QEMU run.

<!-- QMjyOS-PHASE2-PHASE3-STATUS-UPDATE-2026-11-16 -->

## Historical Phase 2 / Phase 3 Status Clarification — 2026-11-16

### 中文：实现边界

本节用于明确阶段集成进度，避免将基础组件、
实验性路径和完整产品能力混为一谈。

**启动与内存：**

- 当前 x86_64 BIOS 启动路径已有构建和启动测试基础。
- Multiboot 启动信息处理与物理内存初始化需要分别验收。
- ELF64 加载相关功能不能自动等同于完整独立地址空间。
- 页面权限、用户页映射和进程级 CR3 隔离必须单独验证。

**任务和进程：**

- 当前 Ring 0 双任务交替测试属于协作式调度。
- 抢占式调度仍需要单独实现和测试。
- 进程 metadata registry 不能代替完整进程管理。
- 独立地址空间、进程切换、线程生命周期和资源回收
  均需要独立验收。

**Ring 3：**

- 基础 CPL3 到 CPL0 特权级转换测试已有记录。
- 完整用户空间隔离和稳定 syscall ABI 仍需继续完成。
- 不应将一次特权级转换测试描述为完整用户态环境。

**文件系统：**

- QFS 的主机端测试和崩溃一致性检查应以实际测试结果为准。
- 持久化、日志、恢复和崩溃重放功能必须分别有实现证据。
- 不应仅凭构建成功推断所有断电恢复场景均可靠。

### CI 扩展记录

本轮新增源码语法、ELF 布局、不支持目标拒绝、
ASan/UBSan、QFS 和 QEMU 检查。

本地已通过的检查包括源码语法、QBuild 构建、
ELF 布局、QBuild 测试、ASan/UBSan 和
git diff --check。

Termux 不支持 LeakSanitizer，内存泄漏检测未完成。

Run #14：
https://github.com/qmjy592/qmjyOS/actions/runs/43826588727

最终 CI 状态需要独立核实。

### English: Integration Boundaries

This section separates foundational components,
experimental paths, and complete product capabilities.

The current x86_64 BIOS path has build and boot-test
foundations. Multiboot information handling and physical
memory initialization require separate verification.
ELF64 loading support does not automatically provide
independent process address spaces.

The Ring 0 two-task test demonstrates cooperative scheduling,
not preemptive scheduling. The process metadata registry
is not a complete process manager.

A basic CPL3-to-CPL0 transition test does not establish
complete user-space isolation or a stable syscall ABI.

QFS persistence, logging, recovery, and crash replay must
each be supported by implementation and test evidence.
A successful build alone does not prove power-loss safety.

The expanded CI includes source syntax, ELF layout,
unsupported target rejection, ASan/UBSan, QFS, and QEMU.
The final Run #14 result must be verified independently.

## Phase 3 runtime integration update — 2026-11-21

This section supersedes the earlier Phase 3 boundary statements above where they say that a per-process CR3/user stack/runtime path is not connected. The earlier text remains as a historical description of the integration package at that time.

### Implemented path

- ELF64 loader core is integrated with the process runtime.
- A private address-space root is created and the user stack is mapped with USER/RW/NX permissions.
- Runtime checks the stack mapping and activates the process CR3 before entering CPL3.
- `int 0x80` syscall entry uses the x86_64 trap frame; test handlers include echo/return and process exit.
- Exit restores the kernel context and reclaims runtime pages.
- Scheduler address-space/CR3 switching has host regression coverage.

### Latest evidence and boundaries

The user reported the QEMU BIOS serial output passing these markers on Termux: `Private PML4 and USER/RW/NX stack: ready`, `Private CR3 activated. Entering CPL3`, `ELF process exit and page reclamation: PASS`, and `Basic privilege transition: PASS`. The raw log was not present in the uploaded review snapshot, so this is user-reported runtime evidence rather than independently replayed evidence in this review container.

Host regression targets include `test-process-runtime`, `test-scheduler-aspace`, and `test-syscall-x86_64-abi`. They do not prove hardware TLB behavior, safe recovery from arbitrary user faults, concurrent process scheduling, or production syscall semantics. User-copy validation currently preflights mappings and then directly copies; complete fault-safe copy recovery is still outstanding.

Remaining Phase 3 work at the 2026-11-21 snapshot included fault-safe user copy, broader user exception recovery, process concurrency, per-task kernel stack/context integration, preemptive scheduling, syscall authorization and ABI stabilization, and security review. The following dated update records later work without rewriting this historical account.

## Phase 3 runtime update — 2026-11-22

- The R1 path now has a supervisor page-fault fixup for the explicit user-copy assembly spans and an active-process `qm_process_runtime_copy_from_user()` wrapper.
- The initial syscall ABI now includes a bounded `write` operation: only descriptors 1 and 2 are accepted; writes are capped at 128 bytes; the user buffer is copied through the active process address space before serial output. The embedded Ring 3 test program exercises it. Host checks reject invalid user ranges and copies without an active process.
- The first R2/R4 source batch gave each fixed task a normal execution stack and a separate 4 KiB TSS.RSP0 interrupt stack, and added PIT-IRQ-driven preemption for two Ring 0 tasks. Those earlier limits are superseded by the unified batch below; the dated record remains as history.
- `QMjy_SMP_ENABLED` defaults to 0. No AP startup, APIC implementation, per-CPU state or SMP-safe lock layer is present in this source snapshot.

## Unified R2/R6 follow-on batch — 2026-11-22

- Two independent ELF processes are now prepared before scheduler start and assigned to two user-task slots alongside two Ring 0 demonstration tasks. The Ring 3 smoke programs therefore enter through the scheduler instead of running as a pre-scheduler one-off probe.
- The process runtime provides a kernel-root/process-root switch operation with READY/RUNNING metadata transitions. Process exit returns to the kernel page-table root before runtime-owned pages are destroyed.
- Each task has separate context and TSS.RSP0 stacks. `ring3_saved_kernel_rsp_ptr` selects a task-owned Ring 0 continuation slot so a suspended user task can return to its own scheduler context after syscall exit or a contained user fault.
- PIT scheduling rotates the fixed four slots on a five-tick quantum. Host tests validate runtime switching, address-space activation, TSS setter selection and user-task setup; those tests do not exercise the CPU's real privilege-transition stack path.
- QBoot BIOS Stage 1 and kernel reads now retry failed EDD operations up to three attempts with drive reset. Stage 2 verifies CRC-32 of the padded kernel before handoff. A host image test checks the stage signatures/sizes, sector layout, CRC constant, an executable model of the assembly CRC loop and image concatenation.
- The UEFI loader now rejects file reads that make no progress or report more bytes than requested. PE/COFF and ELF layout checks pass.
- Host regressions and ASan/UBSan pass, and BIOS/UEFI artifacts build. QEMU was unavailable in the review environment; fresh BIOS/UEFI runtime evidence for scheduled user tasks, TSS.RSP0 switching and the CRC failure path is still required.
- CRC-32 is not cryptographic authentication. Full QBoot menus/entry persistence/Secure Boot, dynamic thread/process lifecycle, AP startup/APIC, per-CPU data and SMP-safe synchronization remain outside this batch.

These increments do not complete Phase 3. Hardware privilege-stack verification, dynamic task/thread lifecycle, production syscall authorization, SMP, complete QBoot and security review remain open.


## Current CI evidence snapshot — 2026-11-21

For commit `927eb3665cb2a9b83670749ed84e2555709ba255`, [GitHub Actions Run #19](https://github.com/qmjy592/qmjyOS/actions/runs/44794506369) was in progress when checked. Code/QBuild validation and the x86_64 BIOS build/QEMU boot job had succeeded. The UEFI/OVMF job was still running. Re-check the run before making a final CI claim.

对于提交 `927eb3665cb2a9b83670749ed84e2555709ba255`，查询时 Run #19 仍在运行。代码/QBuild 验证和 BIOS 构建/QEMU 启动已通过，UEFI/OVMF Job 仍在运行。


## Unified closeout batch 3 — 2026-11-23

The third unified increment extends the process/runtime and scheduler baseline
with explicit `BLOCKED` process state, runtime block/wake transitions, loading a
new private address space while another process is active, reusable user-task
slots, task sleep deadlines, and scheduler wake-up handling. Syscall ABI v1 now
reserves and registers the `getpid`, `yield`, `sleep`, and `spawn` service
numbers alongside the existing exit/echo/write calls. The spawn handler copies
both the process name and bounded ELF image through the active process's
fault-safe user-copy path before loading and scheduling the child.

The x86_64 SMP foundation now includes a bounded per-CPU local-record registry,
CPUID-based APIC ID discovery, per-CPU task/tick fields, and acquire/release
spinlocks with IRQ-save helpers. The BSP registers its local record during
architecture initialization. AP startup, Local APIC initialization/IPI routing,
ACPI MADT enumeration, and cross-core scheduler integration are still gated;
this increment does not claim that secondary CPUs are online.

QBoot gains a source-contract regression test covering BIOS EDD retries,
E820 discovery, kernel CRC32 validation, UEFI bounded file reads and the
ExitBootServices retry contract. The BIOS CRC remains an accidental-corruption
check, not cryptographic authentication. Boot-menu persistence, signed kernel
verification/Secure Boot, and full hardware compatibility testing remain part
of the continuing QBoot work.

Host verification for this increment includes process metadata/runtime tests,
scheduler block/sleep/wake tests, concurrent SMP spinlock tests, syscall ABI
registry tests, QBuild module-plan validation, and BIOS/UEFI image builds.
Real firmware/QEMU execution remains a separate validation step on the target
Termux environment.


## Source audit update — 2026-12-04

The uploaded source snapshot was re-audited. A dedicated round-robin policy source (`sched/policies/round_robin.c`) is now connected to the scheduler and has direct host tests for ready selection and quantum expiry. The module is enabled as an experimental policy in the x86_64 BIOS build. The source-syntax validator now works without `.git`, and CI has a repository-local Markdown link/fence/newline check.

The user-copy runtime self-test had an outstanding failure in the latest user-provided BIOS serial log. The self-test now has an explicit absent-page probe, correct paging-status typing, read-fault and write-fault coverage, and a numeric failure status in serial output. The actual #PF recovery path has not been re-proven in this review environment because QEMU/OVMF are unavailable here. The current host suite passing does not supersede that runtime blocker. Phase 3 is therefore still incomplete; SMP AP startup, dynamic threads, complete QBoot management, comprehensive fault containment and the security audit also remain open.

本次源码快照复审新增独立 Round-Robin 策略源码，并接入调度器和主机测试；无 `.git` 的源码包也可运行语法检查；CI 新增 Markdown 本地链接、代码围栏和换行检查。

用户最近提供的 BIOS 串口日志仍存在 usercopy 运行自测试失败。本次对自测试增加明确的未映射页探测、正确的分页状态类型、读/写故障恢复覆盖和数值失败状态输出。但由于当前审计环境没有 QEMU/OVMF，真实 #PF 恢复路径尚未在本轮重新证明。主机测试通过不能取代该运行时阻塞，因此第三阶段仍未完成；SMP AP 启动、动态线程、完整 QBoot 管理、全面异常隔离和安全审计仍是未完成工作。

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](../audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).


## Current status addendum — 2026-12-07 / 当前状态补充

This dated addendum supersedes the older 2026-12-04 paragraph that reports the user-copy runtime self-test as still failing. The developer subsequently reported fresh BIOS and UEFI QEMU runs passing the recoverable supervisor page-fault user-copy marker, Ring 3 entry, checked write syscall, CPL3-origin PIT preemption with a dedicated RSP0 stack, process exit/page reclamation and scheduler progress. The raw logs remain in the developer's Termux `build/test-evidence/` directory and were not included in the uploaded source archive.

本补充覆盖本文较早的 2026-12-04 状态段落（其中记录 user-copy 运行自测试仍失败）。开发者随后报告新一轮 BIOS 与 UEFI QEMU 运行通过可恢复 supervisor page-fault user-copy 标记、Ring 3 入口、经校验的 write 系统调用、使用独立 RSP0 栈的 CPL3 来源 PIT 抢占、进程退出/页面回收及调度器推进。原始日志仍保存在开发者 Termux 的 `build/test-evidence/` 中，未包含在本次源码压缩包。

Phase 1 and Phase 2 are accepted. Phase 3 runtime validation has passed for the reported single-core BIOS/UEFI paths, but formal acceptance remains pending the SMP/AP-startup and broader lifecycle/security gates. Phase 4 implementation is in progress; the ACPI/PCI/block-device foundations described in the 2026-12-05 batch report are not a complete hardware storage integration.

第一、二阶段已验收。开发者报告的单核 BIOS/UEFI 路径第三阶段运行时验证已通过，但正式验收仍受 SMP/AP 启动以及更广泛生命周期/安全门槛约束。第四阶段正在实现；2026-12-05 批次报告中的 ACPI/PCI/块设备基础并不等于完整硬件存储集成。

See [Phase 3 Closeout Status](../development/PHASE3_CLOSEOUT_2026-12-07_CN_EN.md) for the authoritative current evidence and remaining gates.
