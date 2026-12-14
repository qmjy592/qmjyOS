# QBoot UEFI

An initial x86_64 UEFI boot application and kernel handoff are implemented and included in CI. This directory is no longer only a placeholder. The current path builds `EFI/BOOT/BOOTX64.EFI`, places the x86_64 UEFI-entry ELF kernel on the ESP, obtains firmware memory information, normalizes it into `qm_boot_info_t`, and invokes `ExitBootServices` with MapKey retry handling. Kernel file reads reject zero-length progress and firmware-reported transfer lengths larger than the requested remaining buffer.

The loader reads the checksummed `EFI/QMJYOS/BOOT.CFG` record and presents a two-second boot menu (`R` recovery, `N` normal); timeout or unavailable input uses the configured default. A missing file selects normal mode for compatibility; malformed or unreadable configuration fails closed. Recovery mode is handed to the kernel with `QM_BOOT_FLAG_RECOVERY`, which skips external storage initialization and Ring 3 process launch. `QBOOT_DEFAULT_ENTRY=normal|recovery` controls the generated ESP configuration.

## Verification

- UEFI PE/COFF application and ELF64 kernel build.
- Static ELF64 `PT_LOAD` layout validation.
- OVMF/QEMU runtime serial checks, including handoff and kernel initialization markers.

This is an initial experimental implementation, not a release-ready UEFI boot manager. The default entry is persistent, but there is no runtime configuration editor. Secure Boot, full firmware compatibility, runtime-services use, hardened image/signature policy and final hybrid-image packaging remain incomplete.

> **Current source audit (2026-12-04):** Status, validation evidence and remaining blockers.
