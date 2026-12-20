#!/usr/bin/env python3
"""Static contract checks for the QBoot BIOS and UEFI source paths."""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]


def require(source: str, fragment: str, label: str) -> None:
    if fragment not in source:
        raise AssertionError(f"missing {label}: {fragment!r}")
    print(f"[QBOOT SOURCE PASS] {label}")


def main() -> int:
    stage1 = (ROOT / "boot/bios/qboot_stage1.S").read_text(encoding="utf-8")
    stage2 = (ROOT / "boot/bios/qboot_stage2.S").read_text(encoding="utf-8")
    uefi = (ROOT / "boot/uefi/efi_main.c").read_text(encoding="utf-8")

    # BIOS first stage: validate EDD, use a DAP, and retry bounded reads.
    require(stage1, "movb $0x41, %ah", "BIOS EDD capability probe")
    require(stage1, "cmpw $0xaa55, %bx", "BIOS EDD signature validation")
    require(stage1, "testw $1, %cx", "BIOS EDD packet-access validation")
    require(stage1, "movb $0x42, %ah", "BIOS EDD packet read")
    require(stage1, "movb $3, disk_retries", "BIOS bounded stage-2 retry count")
    require(stage1, "int $0x13", "BIOS disk interrupt")
    require(stage1, "disk_error_message", "BIOS serial-debug failure marker")
    require(stage1, ".org 510", "BIOS boot-sector size contract")
    require(stage1, ".word 0xaa55", "BIOS boot signature")

    # BIOS second stage: bounded sector reads, E820 and padded-image CRC.
    require(stage2, "cmpw $64, %ax", "BIOS bounded transfer size")
    require(stage2, "movb $3, disk_retries", "BIOS kernel-read retry count")
    require(stage2, "movl $0xE820, %eax", "BIOS E820 memory discovery")
    require(stage2, "load_boot_config", "BIOS reserved-sector config read")
    require(stage2, "boot_config_fail", "BIOS invalid-config halt path")
    require(stage2, "QBOOT_RECOVERY_MODE", "BIOS recovery-entry marker")
    require(stage2, "select_boot_entry", "BIOS normal/recovery menu")
    require(stage2, "KERNEL_CRC32", "BIOS expected kernel CRC32")
    require(stage2, "kernel_crc_fail", "BIOS CRC failure halt path")
    require(stage2, "QBOOT_KERNEL_CRC32_OK", "BIOS CRC success marker")
    require(stage2, "QBOOT_LONG_MODE_HANDOFF", "BIOS long-mode handoff marker")

    # UEFI: reject malformed files/segments and make forward progress on reads.
    require(uefi, "file_size == 0 || file_size > maximum_size",
            "UEFI generic file-size bounds")
    require(uefi, "path, EFI_MAX_KERNEL_FILE",
            "UEFI kernel-file size limit")
    require(uefi, "read_boot_config", "UEFI persistent config read")
    require(uefi, "QM_BOOT_FLAG_RECOVERY", "UEFI recovery handoff flag")
    require(uefi, "select_boot_entry", "UEFI normal/recovery menu")
    require(uefi, "attempt < 20U", "UEFI bounded boot-menu timeout")
    require(uefi, "bs->Stall(100000U)", "UEFI boot-menu timer interval")
    require(uefi, "while (offset < file_size)", "UEFI bounded file-read loop")
    require(uefi, "amount == 0 || amount > requested",
            "UEFI zero-progress and over-read rejection")
    require(uefi, "offset += amount", "UEFI read-offset progress")
    require(uefi, "EFI_EXIT_BOOT_SERVICES_MAX_ATTEMPTS",
            "UEFI bounded ExitBootServices attempts")
    require(uefi, "EFI_MEMORY_MAP_MAX_GROWTH_ATTEMPTS",
            "UEFI bounded memory-map growth")
    require(uefi, "bs->GetMemoryMap", "UEFI fresh memory-map acquisition")
    require(uefi, "bs->ExitBootServices", "UEFI ExitBootServices handoff")
    require(uefi, "EFI_INVALID_PARAMETER", "UEFI stale-MapKey retry handling")
    require(uefi, "No Boot Services or protocol methods are called after this point",
            "UEFI post-ExitBootServices contract")

    ap_startup = (ROOT / "arch/x86_64/smp/ap_startup.c").read_text(encoding="utf-8")
    lapic = (ROOT / "arch/x86_64/apic/lapic.c").read_text(encoding="utf-8")
    require(ap_startup, "QM_LAPIC_IPI_INIT", "AP INIT IPI delivery")
    require(ap_startup, "QM_LAPIC_IPI_STARTUP", "AP Startup IPI delivery")
    require(ap_startup, "QM_ERR_TIMEOUT", "AP startup timeout path")
    require(lapic, "QM_LAPIC_ICR_DELIVERY_PENDING", "LAPIC delivery-pending wait")

    print("QBoot BIOS/UEFI source contract tests: PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, AssertionError) as error:
        print(f"QBoot source contract tests: FAIL: {error}", file=sys.stderr)
        sys.exit(1)
