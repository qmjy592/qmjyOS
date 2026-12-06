#!/usr/bin/env python3
"""Static regression checks for the x86_64 fault-safe user-copy return path."""
from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ASM = (ROOT / "arch/x86_64/cpu/usercopy.S").read_text(encoding="utf-8")
ISR = (ROOT / "arch/x86_64/interrupts/excep.S").read_text(encoding="utf-8")
EXCEPTION = (ROOT / "arch/x86_64/interrupts/exception.c").read_text(encoding="utf-8")
ACCESS = (ROOT / "kernel/core/user_access.c").read_text(encoding="utf-8")
MAIN = (ROOT / "kernel/core/main.c").read_text(encoding="utf-8")
TRAP = (ROOT / "include/qmjy/x86_64_trap.h").read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise SystemExit(f"[USERCOPY ASM FAIL] {message}")
    print(f"[USERCOPY ASM PASS] {message}")


def between(source: str, start: str, end: str) -> str:
    first = source.find(start)
    if first < 0:
        raise SystemExit(f"[USERCOPY ASM FAIL] missing anchor: {start}")
    last = source.find(end, first + len(start))
    if last < 0:
        raise SystemExit(f"[USERCOPY ASM FAIL] missing end anchor: {end}")
    return source[first:last]


for direction in ("from", "to"):
    start = f"qm_usercopy_{direction}_fault_start:"
    end = f"qm_usercopy_{direction}_fault_end:"
    fixup = f"qm_usercopy_{direction}_fault_fixup:"
    body = between(ASM, start, end)
    require("rep movsb" in body,
            f"copy_{direction}_user fault range encloses REP MOVSB")
    fixup_body = between(ASM, fixup, ".size qm_x86_64_copy_" + direction + "_user_raw")
    require("movl $1, %eax" in fixup_body and "ret" in fixup_body,
            f"copy_{direction}_user fixup returns the fault status")
    require(ASM.count(start) == 1 and ASM.count(end) == 1 and ASM.count(fixup) == 1,
            f"copy_{direction}_user fault symbols are unique")

require("ISR_ERR 14" in ISR,
        "page-fault ISR accounts for the CPU-pushed error code")
require("je .Lexception_resume" in ISR and ".Lexception_resume:" in ISR and "iretq" in ISR,
        "validated fixup resumes through the saved exception frame")
require("frame->vector == 14U" in EXCEPTION and
        "(frame->cs & 3U) == 0U" in EXCEPTION and
        "qm_usercopy_handle_page_fault(frame)" in EXCEPTION,
        "only supervisor page faults enter the registered user-copy fixup")
require("frame->vector != 14U" in ACCESS and
        "frame->rip < fault_start || frame->rip >= fault_end" in ACCESS and
        "frame->rip = fixup_rip" in ACCESS,
        "C fixup validates vector, half-open instruction range and resume RIP")
require("#define QM_X86_64_TRAP_RESUME         0x8000000000000001ULL" in TRAP and
        "movabsq $0x8000000000000001, %rdx" in ISR,
        "C and assembly agree on the exception-resume sentinel")
require("vm_activate()" in MAIN and
        MAIN.find("vm_activate()") < MAIN.find("qm_usercopy_fault_self_test()"),
        "kernel root is activated before the supervisor-fault self-test")
require("qm_x86_64_copy_from_user_raw(" in ACCESS and
        "qm_x86_64_copy_to_user_raw(" in ACCESS,
        "boot self-test exercises both read and write recovery directions")
require("[Usercopy] Recoverable supervisor page-fault copy fixup: FAIL status=" in MAIN and
        "serial_put_hex32((uint32_t)usercopy_status)" in MAIN,
        "boot failure path prints the numeric self-test status")

print("x86_64 fault-safe user-copy assembly contract: PASS")
