#!/usr/bin/env bash
set -Eeuo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)"
cd "$ROOT"

echo "===== CI: Python source/static and unit tests ====="

python3 tests/qbuild/test_qbuild_core.py
python3 tests/qbuild/test_build_engine.py
python3 tests/boot/test_bios_nxe.py
python3 tests/boot/test_phase3_runtime_markers.py
python3 tests/boot/test_qboot_gdt.py
python3 tests/boot/test_qboot_source_contract.py
python3 tests/boot/test_usercopy_asm_contract.py
python3 tests/boot/test_stage3_resched_gate.py
python3 tests/boot/test_smp_stress_log_checker.py
python3 tests/ci/test_pr_state.py

if [ -f build/qboot/qboot-bios.img ]; then
    python3 tests/boot/test_qboot_bios_image.py \
        build/qboot \
        build/qboot/qboot-bios.img
fi

if [ -f build/qboot-uefi/esp/EFI/BOOT/BOOTX64.EFI ]; then
    python3 tests/boot/test_uefi_pe.py \
        build/qboot-uefi/esp/EFI/BOOT/BOOTX64.EFI
fi

if [ -f kernel64-uefi.elf ]; then
    python3 tests/boot/test_uefi_elf_layout.py kernel64-uefi.elf
fi

echo "[CI PASS] Maintained Python test suite passed."
