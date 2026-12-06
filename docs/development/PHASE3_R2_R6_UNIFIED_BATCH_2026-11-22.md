> **Historical batch record:** For the current 2026-12-07 runtime status and remaining acceptance gates, see [Phase 3 Closeout Status](PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).

# Phase 3 — Unified R2/R6 runtime and boot hardening batch

**Date:** 2026-11-22
**Scope:** x86_64 single-core runtime integration and QBoot BIOS/UEFI hardening.
**Status:** source changes and host/build validation complete in the review environment; fresh QEMU BIOS/UEFI runtime acceptance remains pending.

## R2 — User processes integrated with the scheduler

- The scheduler has four fixed slots: two Ring 0 demonstration tasks and two user-process tasks.
- Kernel initialization loads two independent ELF process instances and validates that their PML4 roots differ, user text is USER/RX, user stacks are USER/RW/NX, and shared kernel mappings remain supervisor-only.
- The processes are configured as scheduler tasks before `task_start()`. This removes the former arrangement in which the Ring 3 smoke test ran before scheduler initialization.
- Every task has a regular context stack and a separate 4 KiB TSS.RSP0 interrupt stack. The scheduler updates the TSS stack top at task activation.
- `ring3_saved_kernel_rsp_ptr` is switched to a per-task saved continuation slot. This lets each user task restore its own suspended Ring 0 continuation after a syscall exit or contained exception.
- Process runtime switching activates either the shared kernel page-table root or a selected process root and updates process READY/RUNNING state with rollback on errors. Exit restores the kernel root before runtime pages are reaped.

## R3/R4 — syscall and scheduling integration

- The embedded Ring 3 smoke program invokes a bounded console `write` syscall through checked copy-from-user, then exits.
- The PIT IRQ advances a five-tick quantum and invokes the scheduler context switch. The fixed round-robin set contains two kernel demo tasks and up to two configured user tasks.
- This is not a dynamic task/thread manager: there is no general create/block/wakeup/join API, no priority scheduling, and no complete user fault policy.
- The syscall surface remains an initial ABI slice, not a stable production ABI or broad authorization model.

## R6 — QBoot hardening increments

- BIOS Stage 1 retries the Stage 2 EDD read up to three times, resetting the selected drive between failed attempts.
- BIOS Stage 2 retries each bounded kernel read transfer up to three times and resets the selected drive between failed attempts.
- The BIOS builder computes CRC-32 over the sector-padded kernel and emits the expected value into `kernel_layout.inc`. Stage 2 computes the CRC before long-mode handoff and fails closed on mismatch.
- `tests/boot/test_qboot_bios_image.py` verifies Stage 1 signature/size, Stage 2 size, kernel sector count/LBA, CRC constant, an executable model of the assembly CRC algorithm, and exact assembled-image concatenation.
- UEFI file reads reject no-progress results and firmware-reported transfer lengths larger than the remaining requested buffer.

CRC-32 detects accidental corruption. It does **not** provide authenticity, signatures, Secure Boot, rollback protection or a trust chain.

## Validation performed in the review environment

- Maintained shell/Python syntax check: PASS.
- Process runtime, scheduler/address-space, user-access fault, syscall ABI, ELF64 loader and process metadata host tests: PASS.
- Memory, paging, heap, VFS, RAMFS, QFS, kernel-foundation, interface and services test targets: PASS.
- QBuild core regression suite: PASS.
- ASan/UBSan host suite: PASS.
- BIOS disk image build and static layout/CRC validation: PASS.
- x86_64 kernel, BIOS image, UEFI PE application and ELF layout builds: PASS.
- No `qemu-system-x86_64` executable was available in the review environment. Therefore no fresh BIOS/UEFI QEMU boot was performed for this batch.

## Still open

- Run fresh BIOS and UEFI QEMU boots on the Termux environment and verify that both user tasks enter CPL3, are PIT-preempted, resume with their own kernel continuation and use their own TSS.RSP0 interrupt stacks.
- Add a runtime negative test that corrupts the padded kernel and confirms BIOS Stage 2 emits `QBOOT_KERNEL_CRC32_FAIL` and halts.
- Add dynamic process/thread creation, full lifecycle and blocking/wakeup.
- Complete syscall ABI and authorization policy; add copy-to-user and broader user-fault recovery.
- Implement AP startup, Local APIC, per-CPU state and SMP-safe locks/scheduling; SMP remains disabled.
- Complete the QBoot boot manager UI, persistent entries, recovery/rollback policy, cryptographic image verification and Secure Boot integration.

This batch advances the runtime and boot foundations but does not complete Phase 3 or make qmjyOS release-ready.

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](../audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).
