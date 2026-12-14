#!/usr/bin/env python3
"""Validate QBoot BIOS image assembly and the kernel CRC32 contract."""
from __future__ import annotations

import pathlib
import re
import sys
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
BUILD = pathlib.Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT / "build/qboot"
IMAGE = pathlib.Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else ROOT / "qboot-bios.img"


def fail(message: str) -> None:
    raise SystemExit(f"[QBOOT IMAGE FAIL] {message}")


def read(name: str) -> bytes:
    path = BUILD / name
    if not path.is_file():
        fail(f"missing image component: {path}")
    return path.read_bytes()


def layout_value(text: str, name: str) -> int:
    match = re.search(rf"^\.equ\s+{re.escape(name)}\s*,\s*(0x[0-9A-Fa-f]+|[0-9]+)\s*$", text, re.M)
    if match is None:
        fail(f"missing {name} in kernel_layout.inc")
    return int(match.group(1), 0)


stage1 = read("stage1.bin")
stage2 = read("stage2.bin")
padded = read("kernel.padded")
config = read("boot.cfg")
layout_path = BUILD / "kernel_layout.inc"
if not layout_path.is_file():
    fail("missing kernel_layout.inc")
layout = layout_path.read_text(encoding="ascii")
sectors = layout_value(layout, "KERNEL_SECTORS")
lba = layout_value(layout, "KERNEL_LBA")
config_lba = layout_value(layout, "BOOT_CONFIG_LBA")
expected_crc = layout_value(layout, "KERNEL_CRC32")

if len(stage1) != 512:
    fail(f"Stage 1 is {len(stage1)} bytes, expected 512")
if stage1[510:512] != b"\x55\xaa":
    fail("Stage 1 boot signature is invalid")
if len(stage2) != 16 * 512:
    fail(f"Stage 2 is {len(stage2)} bytes, expected 8192")
if not padded or len(padded) % 512:
    fail("padded kernel is empty or not sector aligned")
if sectors != len(padded) // 512:
    fail("KERNEL_SECTORS does not match padded kernel size")
if len(config) != 512:
    fail(f"boot config is {len(config)} bytes, expected one sector")
if config[:8] != b"QBOOTCFG":
    fail("boot config magic is invalid")
if int.from_bytes(config[8:10], "little") != 1:
    fail("unsupported boot config version")
if int.from_bytes(config[10:12], "little") != 512:
    fail("boot config size is invalid")
if config[12] not in (0, 1) or config[13] != 2:
    fail("boot config entry selection is invalid")
config_crc = int.from_bytes(config[16:20], "little")
config_for_crc = bytearray(config)
config_for_crc[16:20] = b"\0\0\0\0"
assembly_config_crc = 0xFFFFFFFF
for byte in config_for_crc:
    assembly_config_crc ^= byte
    for _ in range(8):
        carry = assembly_config_crc & 1
        assembly_config_crc >>= 1
        if carry:
            assembly_config_crc ^= 0xEDB88320
assembly_config_crc ^= 0xFFFFFFFF
if (zlib.crc32(config_for_crc) & 0xFFFFFFFF != config_crc or
        assembly_config_crc != config_crc):
    fail("boot config CRC32 is invalid")
if any(config[14:16]) or any(config[20:]):
    fail("boot config reserved bytes are nonzero")
if config_lba != 17:
    fail(f"unexpected config LBA {config_lba}; expected 17")
if lba != config_lba + 1:
    fail(f"unexpected kernel LBA {lba}; expected 18")
actual_crc = zlib.crc32(padded) & 0xFFFFFFFF
# Mirror the bitwise algorithm in qboot_stage2.S so the assembly polynomial,
# reflected bit order and final inversion stay equivalent to standard CRC-32.
assembly_crc = 0xFFFFFFFF
for byte in padded:
    assembly_crc ^= byte
    for _ in range(8):
        carry = assembly_crc & 1
        assembly_crc >>= 1
        if carry:
            assembly_crc ^= 0xEDB88320
assembly_crc ^= 0xFFFFFFFF
if actual_crc != expected_crc or assembly_crc != expected_crc:
    fail(
        f"kernel CRC32 mismatch: layout=0x{expected_crc:08X}, "
        f"zlib=0x{actual_crc:08X}, assembly-model=0x{assembly_crc:08X}"
    )
if not IMAGE.is_file():
    fail(f"missing assembled image: {IMAGE}")
image = IMAGE.read_bytes()
expected = stage1 + stage2 + config + padded
if image != expected:
    fail("assembled BIOS image does not exactly match its verified components")

print("[QBOOT IMAGE PASS] Stage 1 signature and size")
print("[QBOOT IMAGE PASS] Stage 2 size")
print("[QBOOT IMAGE PASS] Persistent boot config sector and CRC32")
print(f"[QBOOT IMAGE PASS] Kernel sector count and LBA ({sectors} sectors, LBA {lba})")
print(f"[QBOOT IMAGE PASS] Padded kernel CRC32 0x{actual_crc:08X}")
print("[QBOOT IMAGE PASS] Assembled image component layout")
