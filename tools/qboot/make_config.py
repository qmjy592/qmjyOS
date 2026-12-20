#!/usr/bin/env python3
"""Create a checksummed QBoot BIOS-sector / UEFI-file configuration."""
from __future__ import annotations

import argparse
import pathlib
import zlib

CONFIG_SIZE = 512
ENTRY_IDS = {"normal": 0, "recovery": 1}


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--entry", choices=ENTRY_IDS, default="normal")
    parser.add_argument("--output", required=True, type=pathlib.Path)
    args = parser.parse_args()

    data = bytearray(CONFIG_SIZE)
    data[:8] = b"QBOOTCFG"
    data[8:10] = (1).to_bytes(2, "little")
    data[10:12] = CONFIG_SIZE.to_bytes(2, "little")
    data[12] = ENTRY_IDS[args.entry]
    data[13] = 2
    data[16:20] = (zlib.crc32(data) & 0xFFFFFFFF).to_bytes(4, "little")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(data)


if __name__ == "__main__":
    main()
