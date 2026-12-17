# Stage 3 / Stage 4 patch series (branch `stage3-smp-sched-2026-12-17`)

Base: `c2aa496210a9bd93eec4223823fd825b5bf1cb70` (current `main`).

This branch carries the change set as reviewable patch files instead of a rewritten tree.
`.github/workflows/stage3-verify.yml` applies them in order, then builds and runs the
SMP verification, so CI evidence always refers to the patched kernel.

Apply locally:

```sh
git checkout -b stage3-smp-sched c2aa496
for p in stage3/*.patch; do git apply --check "$p" && git apply "$p"; done
make -B kernel.elf SMP_SCHED=1
HOST_CC=clang make -B test-smp-scheduler test-scheduler-aspace test-ap-startup test-pci-mmio-intx
bash tools/qemu_smp_sched_test.sh bios      # requires qemu-system-x86_64
```

| Patch | Content |
| --- | --- |
| 0001 | task table locking, single-entry ready queue, dispatch/migration arbitration, wakeup races |
| 0002 | per-CPU scheduler core, AP online sync, reschedule IPI wiring, AP wait state machine |
| 0003 | build switch `SMP_SCHED`, module-plan registration, PCI BAR MMIO + INTx routing |
| 0004 | host tests: online sync, no duplicate enqueue, dispatch ownership, dispatch-vs-migrate race, PCI MMIO/INTx |
| 0005 | QEMU/CI gates, boot-marker alignment, docs |

Nothing here is merged, and `main` is untouched.
