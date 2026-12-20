# Phase 4 Batch 1 Delivery Record / 第四阶段第一批交付记录

**Source baseline:** user-provided `qmjyOS-phase4-current-source.tar.gz`
**Batch scope:** x86_64 Local APIC xAPIC control foundation, build/test integration, and Phase 4 evidence boundary.
**Acceptance:** this is an implementation batch, not Phase 4 acceptance.

## Implemented in this batch / 本批已实现

- Added `arch/x86_64/apic/lapic.h` and `lapic.c` with an injected MSR/MMIO backend. It validates the APIC physical base, rejects x2APIC mode, enables the xAPIC MSR bit, reads the APIC ID/version, sets TPR and the spurious-vector register, acknowledges EOI, and sends bounded-wait IPIs.
- Added `tests/kernel/lapic_test.c` for successful initialization, register programming, EOI, IPI destination/vector, x2APIC rejection, mapping failure and alignment failure.
- Added `arch/x86_64/apic/ioapic.h` and `ioapic.c`: callback-backed IOREGSEL/IOWIN access, controller ID/version discovery, GSI range validation, redirection programming with mask-before-update ordering, destination APIC ID, polarity/trigger selection and mask control under an IRQ-safe spinlock.
- Added `tests/kernel/ioapic_test.c` for GSI bounds, active-low/level flags, destination, mask/unmask and injected write failure.
- Added both APIC sources to the QBuild `SMP` source map.
- Added `make test-lapic` and included it in QBuild's default test target list.
- Existing ACPI MADT, PCI and per-CPU foundations were retained without being re-labelled as complete hardware subsystems.

## Validation executed in the build container / 本次容器验证

The following commands passed:

- `make test-lapic`
- `make test-ioapic`
- `make test-smp-primitives`
- `make test-acpi-madt`
- `make test-pci`
- Local APIC and IOAPIC tests with AddressSanitizer and UndefinedBehaviorSanitizer: PASS.
- The complete QBuild host-test target set (all targets except `test-boot`): PASS.
- QBuild's 17 internal regression tests: PASS.
- BIOS kernel/image build: PASS.
- UEFI kernel, PE/COFF application and ELF layout build: PASS.
- `tools/ci/check_docs.py`: PASS (53 Markdown files, 47 local links).
- `tools/ci/check_sources.sh`: PASS (35 shell files, 50 Python files).

The full QBuild `test` command was also attempted. Its host tests and BIOS image build completed, but the aggregate command returned failure because `qemu-system-x86_64` is not installed in this build container. No BIOS/UEFI runtime boot result is claimed. These are host-side tests using injected/fake hardware. They do not prove physical MMIO mapping, real interrupt delivery, AP startup, or multi-core scheduling.

## Explicitly deferred / 跳过且未验收

The following work was intentionally not represented as complete because the supplied source does not provide the required end-to-end integration or target-runtime evidence:

1. Real-mode AP trampoline, INIT/SIPI sequencing, AP startup stacks, startup timeout/recovery and online handshake.
2. Firmware-to-driver IOAPIC discovery/mapping, PIC-to-APIC transition, local APIC timer calibration and interrupt-vector integration. The new IOAPIC register/GSI routing library is host-tested but not wired to boot or ACPI enumeration.
3. x2APIC MSR access and topology modes beyond the xAPIC 8-bit destination interface; INIT/SIPI delivery sequencing is deliberately rejected by this batch.
4. Per-CPU scheduler run queues, cross-CPU task migration, TLB shootdown, reschedule IPIs, and SMP-safe scheduler/process locks.
5. PCI BAR reservation/allocation, MMIO page mapping, MSI/MSI-X, PCI IDE controller registration into the block-device layer, AHCI/NVMe/DMA.
6. Storage-to-VFS recovery integration, QBoot entry/recovery manager, installer/recovery environment, full bilingual boot/install UX, and release/SBOM packaging.
7. QEMU BIOS/UEFI multi-vCPU runtime proof and a fresh remote GitHub Actions run for this exact batch.

## Safety and integration boundary / 安全与集成边界

The LAPIC and IOAPIC implementations are deliberately callback-backed. The caller must supply a correct uncached/device-memory mapping and privileged MSR callbacks. This batch does not call `qm_lapic_init()` from the boot path and does not enable AP startup or replace the existing PIC timer path. The APIC drivers must therefore be treated as isolated, tested foundations until MMIO mapping attributes, ACPI-to-IOAPIC discovery, interrupt routing and boot integration are implemented and tested together.

Do not mark `SMP` as production-ready or Phase 4 as accepted based on this batch. Existing module status remains experimental.
