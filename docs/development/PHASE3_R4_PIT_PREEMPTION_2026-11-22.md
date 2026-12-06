> **Historical batch record:** The runtime-preemption acceptance status was updated by later BIOS/UEFI QEMU runs. See [Phase 3 Closeout Status](PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).

# Phase 3 R4 — PIT-driven fixed-task preemption

**Implementation batch:** 2026-11-22
**Scope:** x86_64, single-core, two fixed Ring 0 demonstration tasks.
**Acceptance:** implementation and host-test coverage added; BIOS/UEFI runtime acceptance remains pending until the QEMU tests are rerun on the target environment.

## Changes

- PIT IRQ handling now acknowledges the PIC and then advances a five-tick scheduler quantum.
- At the quantum boundary, the IRQ handler invokes the existing task context-switch path. The interrupted task's IRQ/C call frames remain on its own kernel stack and are resumed later.
- The two demo task bodies no longer call `task_yield`; both depend on timer preemption to make progress.
- A newly entered task enables interrupts in `task_trampoline`. The bootstrap path no longer enables interrupts before `task_start`, avoiding a timer switch on the bootstrap stack.
- Serial output calls mask local interrupts for the duration of a complete write so messages from preempted tasks do not interleave.
- Heap metadata operations mask local interrupts on freestanding x86_64. This is a single-core preemption guard, not an SMP lock.
- Each fixed task now has a normal execution stack and a separate 4 KiB TSS.RSP0 interrupt stack; the scheduler updates TSS.RSP0 on each context switch. The host test checks distinct aligned stack tops using a setter stub only.
- The scheduler host test checks that fewer than five timer ticks do not switch tasks and that the fifth tick switches address space and TSS RSP0 with the task.

## Limitations

- This does not implement dynamic task creation, blocking, sleeping, priority scheduling, task reaping, user-process scheduling, or SMP.
- The separate TSS interrupt stacks do not yet prove a real CPL3-to-CPL0 hardware stack switch while a scheduled user task is active; the current Ring 3 smoke test still runs before scheduler initialization.
- The matching Phase 3 batch also adds an initial Ring 3 `write` syscall with strict fd/length bounds and the active-process copy-from-user helper. The syscall path is source/build/host-validated; hardware execution still needs fresh QEMU evidence.
- SMP defaults are now explicitly disabled in `include/qmjy/config.h`; the fixed Ring 0 PIT demo is not a full process/thread preemption capability.
- The TSS RSP0 setter test remains a host stub. Real CPL3-to-CPL0 interrupt-stack switching for scheduled user processes is not proven by this batch.
- QEMU BIOS and UEFI serial marker tests must be run after applying the patch. Host tests do not substitute for that runtime evidence.
- The heap interrupt guard does not make the allocator safe for multiple CPUs or protect caller-owned object lifetimes.


## Superseding unified R2/R6 follow-on batch — 2026-11-22

The implementation scope above is preserved as the initial R4 batch record. A later unified source batch extends the fixed scheduler from two Ring 0 task slots to two Ring 0 slots plus two user-process slots. The two ELF processes are prepared before scheduler start and are selected through the PIT-driven scheduler; per-task TSS.RSP0 interrupt stacks and per-task Ring 3 kernel continuation slots are updated on each switch. The process runtime switches between process CR3 roots and the shared kernel root, and exit returns to the kernel root before reaping pages.

The same batch hardens the QBoot BIOS disk path with bounded EDD retries and a CRC-32 check of the sector-padded kernel image, and rejects invalid UEFI file-read progress/length results. Host tests, sanitizer runs, static QBoot image validation and BIOS/UEFI builds passed in the review environment. QEMU was not available there, so hardware runtime acceptance of the scheduled user tasks and TSS stack path remains pending. CRC-32 is not a signature; full boot-manager and Secure Boot work remain incomplete.

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](../audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).
