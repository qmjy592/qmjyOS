# qmjyOS Phase 3 SMP scheduler core and Phase 4 PCI integration — 2026-12-17

**Status date:** 2026-12-17
**Scope:** Phase 3 per-CPU scheduling foundation; Phase 4 PCI MMIO and INTx integration.
**Evidence type:** host tests only. No QEMU/OVMF run and no kernel build were produced for this change set; see §5.

本文档记录本次推进的内容、证据边界和仍然开放的验收门槛。主机测试、QEMU/OVMF 运行和真实硬件验证是不同证据类型，本文件只提供主机侧证据。

## 1. Phase 3 — per-CPU scheduler core / 单核到多核调度基础

Before this change the kernel had one global task table with a global ready scan and a single shared idle task. APs started their LAPIC, ran timer/IPI tests, and then stayed in a `sti; hlt` loop; they never entered the scheduler.

本次改动把调度状态从"全局单份"改成"每 CPU 一份"，并打通跨核唤醒的通知路径。

### 1.1 New per-CPU scheduler state (`sched/core/sched_cpu.[ch]`)

- `qm_sched_cpu_t` holds, per logical CPU: the owned run queue, current task, idle task, online/started flags, pending-reschedule flag, quantum counter, tick/switch/migration counters.
- `qm_sched_cpu_enqueue/dequeue/remove` own all ready-queue traffic, so a task is queued exactly once on exactly one CPU.
- `qm_sched_cpu_resched()` records a pending reschedule and, only when the target is a *remote* CPU, sends the reschedule IPI through an injected transport. The pending flag is set even when the transport fails, so a wakeup is never lost.
- The module is transport-neutral: host tests install a counting stub, the kernel installs the LAPIC fixed-IPI sender.

### 1.2 Task table locking

- `sched/core/task.c` now takes a table spinlock (with local interrupts disabled) for every state transition, ready-queue ownership change and thread/process slot claim.
- Wakeups from another CPU set `TASK_READY`, enqueue on the owner CPU and request a reschedule, instead of requiring the waking CPU to be the owner.

### 1.3 Affinity, migration and cross-core wakeups

- `struct task` gained `home_cpu`; every enqueue targets that CPU.
- `task_set_home_cpu()` / `task_migrate()` move a task between CPUs. Only `READY` and `BLOCKED` tasks may migrate; the currently running task cannot, and an offline CPU is rejected.
- `task_ready_wake()` is the single wakeup path (timer expiry, explicit wake, pending wake) and always ends with a reschedule request on the owner CPU.

### 1.4 Reschedule IPI and AP scheduler entry

- New vector `QM_LAPIC_RESCHED_VECTOR` (0xF2). `irq_handler()` EOIs, consumes the pending flag and calls `task_reschedule_point()`, which switches immediately when a runnable task is waiting.
- `qm_ap_send_fixed_ipi()` sends a fixed-delivery IPI from the caller's own LAPIC (BSP borrows its LAPIC through the new `qm_ap_bsp_lapic()` hook).
- `task_start_ap_scheduler(cpu_id)` gives an AP its own idle context and a loop that only dequeues tasks owned by that CPU, switching to its own idle context when the queue is empty.
- AP participation is **opt-in** and **off by default**: `QMjy_SMP_SCHED_ENABLED` defaults to 0, so the validated single-core boot path and the AP timer/IPI test path are unchanged. With the flag off, `task_smp_scheduler_enabled()` returns 0 and APs keep their existing idle loop.

## 2. Phase 4 — PCI MMIO mapping and INTx routing

`qm_pci_probe_bars()` could size and restore BARs, and `qm_pci_resource_allocate()` could reserve address windows, but nothing turned a BAR into a usable kernel mapping or routed a legacy interrupt. Two modules close that gap.

### 2.1 `drivers/pci/pci_mmio.[ch]` — BAR to MMIO mapping

- `qm_pci_mmio_map_bar()` validates the BAR (memory BAR only, assigned base, non-zero size), aligns the physical base down to a page and rounds the size up **including the skipped leading bytes** — a BAR at `...0F00` with size `0x200` maps two pages, not one. The host test covers exactly this case; the naive size calculation was wrong before.
- Repeat maps of the same device/function/BAR increment a reference count and return the existing virtual base; the mapping callback runs once.
- The map callback is invoked outside the lock (it may touch page tables) and the table is re-checked afterwards, so a concurrent map of the same BAR unmaps the loser instead of leaking a mapping.
- Unmap decrements the reference count and only calls the unmap callback at zero. A failed map leaves no state behind.

### 2.2 `drivers/pci/pci_intx.[ch]` — INTx to IOAPIC routing

- `qm_pci_intx_swizzle()` implements the standard `(pin + device) mod 4` rotation. Note the rotation uses the **device number on the bus**, not the packed slot/function index.
- `qm_pci_intx_route()` reads interrupt line/pin from config offset `0x3C`, rejects pin 0 (no INTx) and out-of-range pins, maps the swizzled pin onto `pirq_base_gsi`, and programs the IOAPIC redirection entry through `qm_ioapic_route_gsi()`.
- Config-space read failures propagate and never program the IOAPIC.

## 3. Evidence produced in this change set

Host tests (all passing with `HOST_CC=gcc`):

| Test | Covers |
|---|---|
| `test-smp-scheduler` (new) | per-CPU state isolation, reschedule pending/IPI counts, remote-vs-local reschedule, transport failure keeping the flag, affinity and migration rules, concurrent two-CPU enqueue/dequeue stress with CPU-ownership verification |
| `test-pci-mmio-intx` (new) | BAR validation, page alignment and size rounding, dedup + reference counting, unmap at zero, failed-map rollback, table exhaustion, INTx swizzle table, IOAPIC programming, pin 0 / config failure / GSI range rejection |
| `test-scheduler-aspace` | unchanged single-core scheduling regression (still passes after the per-CPU refactor) |
| `test-ap-startup` | unchanged AP startup handshake test (still passes) |
| `test-qbuild`, `test-python`, `test-qboot-source`, … | unchanged suites |

New tests are registered in `Makefile` and in `DEFAULT_TEST_TARGETS` of `tools/qbuild/qbuild_core.py`.

## 4. Repository hygiene

- Removed Termux-only absolute shebangs (`#!/data/data/com.termux/...`) from 9 maintained scripts; they now use `/usr/bin/env`. The previous shebangs made these scripts unrunnable on any non-Termux host, including the Ubuntu CI runner.
- The scheduler banner changed to `Scheduler initialized (2 kernel tasks, 8 user task slots, per-CPU idle contexts).`; the QEMU boot scripts and the Phase 3 marker test were updated to match in the same change.

## 5. Evidence boundary — what this does NOT prove / 证据边界

- **No kernel build was produced here.** This environment has no clang/ld.lld and no package index, so `kernel.elf` and the BIOS/UEFI images were not rebuilt. Kernel sources were only syntax-checked (`gcc -ffreestanding -mno-red-zone -fsyntax-only`) for `sched/core/task.c`, `arch/x86_64/smp/ap_startup.c`, `arch/x86_64/interrupts/irq.c` and `kernel/core/main.c`.
- **No QEMU/OVMF run.** Nothing here proves AP task execution, per-CPU preemption, TLB behaviour, lock contention on real hardware, or that `QMjy_SMP_SCHED_ENABLED=1` boots.
- **Host tests under-specify SMP.** They run on one machine with simulated CPUs; they validate logic and locking structure, not memory ordering on real cores.
- **PCI work is register-level only.** No PCI hardware/QEMU evidence, no ACPI `_PRT` parsing (the PIRQ base GSI is caller-supplied), no MSI/MSI-X routing integration with this path, no AHCI/NVMe/DMA backend.

## 6. Remaining gates / 仍开放的门槛

Phase 3:

1. Build and boot `QMjy_SMP_SCHED_ENABLED=1` on BIOS and UEFI QEMU with `-smp 2/4`; capture per-AP task execution evidence.
2. Scheduler stress: concurrent wakeups, migration storm, lock contention, and a check that no task is queued twice or lost.
3. TLB shootdown for cross-core address-space changes (still absent; migration of user tasks is therefore restricted in practice).
4. Userspace `clone`/thread ABI and full process lifecycle concurrency.

Phase 4:

1. Wire `qm_pci_mmio` into an actual driver (IDE/AHCI) and map BARs with real page-table attributes (currently the map callback is supplied by the caller).
2. ACPI `_PRT` / interrupt-source override parsing to replace the caller-supplied PIRQ base.
3. AHCI + DMA backend and storage-to-VFS error containment.

## 7. How to reproduce the host evidence / 复现命令

```
HOST_CC=gcc make -B test-smp-scheduler
HOST_CC=gcc make -B test-pci-mmio-intx
HOST_CC=gcc make -B test-scheduler-aspace
HOST_CC=gcc python3 tools/qbuild/qbuild_core.py test --arch x86_64 --boot bios --jobs 4
```

The last command still fails in this environment at `boot/bios/boot.o` with `Error 127`, because `clang` is not installed; every gcc-based host target passes.

## 2026-12-17 update: AP scheduling switch and its verification gate

### What changed after the first patch review
- `Makefile`: new opt-in switch `SMP_SCHED` (default `0`). `make SMP_SCHED=1` appends
  `-DQMjy_SMP_ENABLED=1 -DQMjy_SMP_SCHED_ENABLED=1` to `CFLAGS_64`; the default build is unchanged.
- `arch/x86_64/smp/ap_startup.c`: fixed two real ordering bugs that made the switch unusable.
  The AP now publishes `ap_started` **before** it can enter the scheduler (otherwise the BSP
  bring-up loop always timed out), and it waits for the BSP to arm AP scheduling instead of
  calling `task_start_ap_scheduler()` before `task_init()` and halting on the expected failure.
  The wait is bounded (`QM_AP_SCHED_READY_SPINS`); on timeout the AP stays in its idle loop.
- `sched/core/task.c`: new `task_smp_scheduler_arm()` / `task_smp_scheduler_ready()` gate,
  `task_smp_selftest_start()` (one demo task created per online AP and migrated onto it) and
  `task_smp_demo_runs()` counters. Each demo task prints `[SMP-SCHED] task tag=... executed on
  cpu=...` from its **own** CPU context and then heartbeats while yielding.
- `kernel/core/main.c`: when the switch is on, queues the self-test tasks and arms AP
  scheduling right before `task_start()`.
- `tools/qemu_smp_sched_test.sh`: builds with `SMP_SCHED=1` and runs QEMU with `-smp 2` and
  `-smp 4`, requiring a queued-task marker, an executed-task marker and a heartbeat per AP,
  and failing on any panic/exception marker.
- `.github/workflows/c-cpp.yml`: new `smp-sched-qemu` job that runs the script on every push/PR.

### Evidence boundary (unchanged in nature)
- Host side: `test-smp-scheduler`, `test-pci-mmio-intx`, `test-scheduler-aspace`,
  `test-ap-startup` pass; the full qbuild suite still fails only on `boot/bios/boot.o`
  (`Error 127`, no clang in this environment), so **no kernel was built and no QEMU run
  happened here**. The AP-scheduler claim therefore rests on the CI job above, not on this host.
- Still open after this step: TLB shootdown, SMP stress/lock-contention/duplicate-wakeup and
  migration stress, deadlock detection, ACPI `_PRT`, PCI MMIO wired into real drivers,
  AHCI + DMA, storage-to-VFS integration, UEFI variant of the scheduler gate.

## 2026-12-17 review round 2: five blocking fixes and the first real kernel build

### Blocker 1 - AP online state was wiped by `qm_sched_cpu_init_all()`
`task_init()` runs *after* SMP bring-up and starts by zeroing every per-CPU record, so every
AP looked offline to the scheduler: `task_migrate()` refused every AP and the self-test queued
nothing while still printing its banner. Added `qm_sched_cpu_sync_online()`, called at the end
of `task_init()`, which re-derives availability from the platform CPU-local registry, plus
`qm_sched_cpu_online_count()`, a new `[SMP] Scheduler-visible online CPUs: 0x...` marker, and a
`task_smp_selftest_start()` that now **fails** instead of reporting a self-test that queued
nothing. Host test `test_online_state_sync` pins both the bug and the fix.

### Blocker 2 - the AP ready-wait could lose the CPU forever
The previous bounded spin (timeout -> plain idle loop) meant a slow BSP permanently kept the AP
out of the scheduler. Replaced with a resumable wait state: the AP parks in `sti; hlt` and
re-checks `task_smp_scheduler_ready()` after every wakeup (its own LAPIC timer keeps firing), so
no timeout exists and the arm event can never be missed.

### Blocker 3 - dispatch and migration raced on the same task
AP dispatch now performs dequeue, `home_cpu` validation, `READY -> RUNNING`, and the `current`
publication inside the task table lock (`task_ap_dispatch_once()`, split out of the loop so it is
testable). `task_migrate()` uses the same lock and refuses any non-`READY`/non-`BLOCKED` task, so
a task being dispatched can no longer be moved underneath its CPU. `test_dispatch_owns_task` and
`test_dispatch_vs_migrate_race` cover both directions.

### Blocker 4 - cross-CPU state, locks and lost/duplicate wakeups
- Documented lock order: `g_task_table_lock` -> per-CPU run-queue lock -> nothing; no path takes
  the table lock while holding a queue lock; `switch_to()` is never called with a lock held.
- New `queued` flag makes a READY task present on its run queue **exactly once**; a second wake
  can no longer create a duplicate entry (`test_no_duplicate_enqueue`).
- `task_wake_expired()` now runs under the table lock (it previously raced remote wakeups).
- `scheduler_ticks` is atomic; `task_sleep_current()` reads it atomically.
- Block/sleep no longer pre-set `TASK_BLOCKED` outside the lock: the transition happens inside
  the switch helper, which also consumes a racing `wake_pending` and keeps the task running
  instead of dropping the wakeup.
- `task_exit()` dropped its lock before switching (the switch helper re-takes it; the spinlock is
  not recursive - the previous arrangement would have self-deadlocked).
- Idle contexts now stay `TASK_RUNNING` while executing instead of masquerading as READY.

### Blocker 5 - reschedule IPI on APs, idle and teardown paths
`task_reschedule_point()` now trusts only this CPU's own dispatch pointer and requires
`qm_sched_cpu_is_started(cpu_id)`. Previously an AP that had not yet entered its scheduler
borrowed the BSP's global `current_task` mirror and could switch the wrong context on the wrong
CPU. On an unstarted AP the IPI is a no-op and the pending flag is picked up by the next
dispatch step. The BSP-only global mirror is now only reachable from logical CPU 0.

### Build integration bug found by the real build
`sched/core/sched_cpu.c`, `drivers/pci/pci_mmio.c` and `drivers/pci/pci_intx.c` were never
registered in `tools/qbuild/module_plan.py`, so the kernel link failed with undefined
`qm_sched_cpu_*` symbols. They are now mapped into `SCHEDULER` and `DRIVER_PCI`; the module plan
check passes with 59 modules / 26 mapped modules.

### First real kernel build (LLVM toolchain, not the distro clang package)
This host has no clang/lld packages (`archive.ubuntu.com` returns 503), so the build used
`zig cc` (LLVM/clang frontend, LLD 22) through thin wrapper scripts:
- `make -B kernel.elf SMP_SCHED=1` -> success, `kernel.elf` (ELF32 Multiboot wrapper) +
  `kernel64.elf` (ELF64, x86-64), load segments from 0x100000.
- `make -B kernel.elf` (default) -> success, macro absent.
- `make -Bn` shows `-DQMjy_SMP_SCHED_ENABLED=1` on 50 compile lines with `SMP_SCHED=1`, and zero
  occurrences for the default build and for `SMP_SCHED=0`.

### Test results for this round
| Check | Result |
| --- | --- |
| `test-smp-scheduler` (incl. 4 new cases) | PASS |
| `test-scheduler-aspace` | PASS |
| `test-ap-startup` | PASS |
| `test-pci-mmio-intx` | PASS |
| full qbuild host suite | only `boot/bios/boot.o` fails (`Error 127`, no clang package) |
| `tools/ci/run_python_tests.sh`, `check_sources.sh`, `check_docs.py` | PASS |
| `module_plan.py --check` | PASS |

### Evidence boundary (explicit)
No QEMU run happened on this host: `qemu-system-x86_64` is not installable here (apt 503). The
`[SMP-SCHED] task ... executed on cpu=...` claim is therefore **not** verified by a local
emulator run; it is verified only by the `smp-sched-qemu` CI job, which builds with
`SMP_SCHED=1` and asserts, per AP, the scheduler-loop marker, the queued-task marker, the
executed-task marker and at least two heartbeats. That job fails if QEMU is missing, so it can
never report a pass it did not run.

### Known limitations after this round
- APs do not take timer preemption (`QM_LAPIC_TIMER_VECTOR` on an AP only EOI); AP tasks rotate
  on `yield`/block, and a cross-core reschedule IPI does preempt them.
- TLB shootdown, SMP stress/lock-contention/duplicate-wakeup suites, deadlock detection,
  ACPI `_PRT`, PCI MMIO wired into real drivers, AHCI + DMA and storage-VFS integration are
  still not started.
