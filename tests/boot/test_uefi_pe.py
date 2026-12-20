#!/usr/bin/env python3
"""Validate the generated x86_64 UEFI PE/COFF application without llvm-readobj."""
from pathlib import Path
import struct
import sys


def fail(message: str) -> None:
    raise SystemExit(f"[UEFI PE FAIL] {message}")


def main() -> int:
    if len(sys.argv) != 2:
        fail("usage: test_uefi_pe.py BOOTX64.EFI")
    path = Path(sys.argv[1])
    data = path.read_bytes()
    if len(data) < 0x100 or data[:2] != b"MZ":
        fail("missing DOS MZ header or file is truncated")
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_offset > len(data) - 24 or data[pe_offset:pe_offset + 4] != b"PE\0\0":
        fail("missing PE signature")

    coff = pe_offset + 4
    machine, sections, _timestamp, _symtab, _symbols, optional_size, _chars =         struct.unpack_from("<HHIIIHH", data, coff)
    if machine != 0x8664:
        fail(f"expected IMAGE_FILE_MACHINE_AMD64 (0x8664), got 0x{machine:04x}")
    if sections == 0:
        fail("PE image has no sections")

    optional = coff + 20
    if optional_size < 70 or optional > len(data) - optional_size:
        fail("optional header is truncated")
    magic = struct.unpack_from("<H", data, optional)[0]
    entry = struct.unpack_from("<I", data, optional + 16)[0]
    subsystem = struct.unpack_from("<H", data, optional + 68)[0]
    if magic != 0x20B:
        fail(f"expected PE32+ optional header (0x20b), got 0x{magic:04x}")
    if entry == 0:
        fail("EFI application entry point is zero")
    if subsystem != 10:
        fail(f"expected EFI_APPLICATION subsystem (10), got {subsystem}")

    section_table = optional + optional_size
    section_table_end = section_table + sections * 40
    if section_table_end > len(data):
        fail("section table extends beyond the file")
    print(f"[UEFI PE PASS] {path}: AMD64 PE32+ EFI application")
    print(f"  entry RVA: 0x{entry:x}; sections: {sections}; subsystem: EFI_APPLICATION")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
