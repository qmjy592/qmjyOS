# Phase 3 runtime revalidation (2026-12-20)

## Purpose

This branch is based on the current `main` after QBuild 2.0.0 integration and the syscall return-context diagnostics merge. It reruns the existing Stage 3 gate against that exact source tree. The prior Stage 3 gate result is historical evidence only; it is not reused as a result for this branch.

## Known historical failure

The previous Stage 3 gate at commit `116066c6c7ea460ef029515458fa76141d83f497` failed. Its recorded symptoms included:

- UEFI four-CPU stress did not meet the AP1 heartbeat requirement.
- BIOS and UEFI two-CPU stress runs failed.
- Some runs reported rejected syscall return contexts and process address-space activation failures.
- The ordinary CI at that historical commit passed, demonstrating that boot/build success did not establish SMP stress correctness.

Historical run: https://github.com/qmjy592/qmjyOS/actions/runs/50048879377

## Changes available on this baseline

- QBuild 2.0.0 is integrated on `main`.
- Per-CPU scheduler and AP startup code from the previously merged Stage 3 work is present.
- CPL3 syscall return-context validation now exposes a first-failure reason under `QM_SMP_STRESS`, while preserving the public permission-error contract.

## Acceptance rule

The Stage 3 gate must be rerun on this branch. BIOS and UEFI functional scheduler tests and stress tests are evaluated independently. A configuration is PASS only when its command exits successfully and the stress-log invariant checker passes. A missing log, skipped command, timeout, panic, or unavailable test is not PASS.

Do not mark Stage 3 complete until both firmware stress paths pass and the evidence corresponds to this branch's exact commit.
