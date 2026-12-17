#!/usr/bin/env python3
"""Static regression checks for the LAPIC reschedule IPI (vector 0xF2) path.

The QEMU SMP gate used to panic every AP with an unexpected-interrupt dump at
qm_ap_trampoline_entry, because nothing installed a gate for 0xF2 while
qm_sched_cpu_resched() was already sending it.  These checks pin the three
pieces that have to stay in place: the vector constant, the assembly entry with
a correct interrupt frame, the IDT gate installed after the default 242 stub,
and the dispatch path that acknowledges the LAPIC and only switches on a CPU
that actually owns a scheduler loop.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
LAPIC_H = ROOT / "arch/x86_64/apic/lapic.h"
IDT_C = ROOT / "arch/x86_64/idt/idt.c"
IRQ_S = ROOT / "arch/x86_64/interrupts/irq_entry.S"
IRQ_C = ROOT / "arch/x86_64/interrupts/irq.c"
SCHED_C = ROOT / "sched/core/sched_cpu.c"


def require(condition, message):
    if not condition:
        print(f"[FAIL] {message}", file=sys.stderr)
        raise SystemExit(1)
    print(f"[PASS] {message}")


lapic = LAPIC_H.read_text(encoding="utf-8")
idt = IDT_C.read_text(encoding="utf-8")
irq_s = IRQ_S.read_text(encoding="utf-8")
irq_c = IRQ_C.read_text(encoding="utf-8")
sched = SCHED_C.read_text(encoding="utf-8")

require(re.search(r"#define\s+QM_LAPIC_RESCHED_VECTOR\s+0xF2U", lapic) is not None,
        "reschedule vector is defined as 0xF2")

require(re.search(r"extern\s+void\s+lapic_resched_entry\s*\(void\)\s*;", idt) is not None,
        "idt.c declares the reschedule entry point")

gate = re.search(
    r"set_idt_gate\(\s*QM_LAPIC_RESCHED_VECTOR\s*,\s*\(uint64_t\)\s*lapic_resched_entry\s*\)",
    idt)
require(gate is not None, "idt.c installs a gate for the reschedule vector")

default_stub = idt.find("set_idt_gate(242,")
require(default_stub >= 0, "default unexpected-interrupt stub for 242 still exists")
require(default_stub < gate.start(),
        "reschedule gate is installed after the default 242 stub")

body = re.search(
    r"lapic_resched_entry:\s*\n\s*pushq?\s+\$0\s*\n\s*pushq?\s+\$242\s*\n\s*jmp\s+irq_common",
    irq_s)
require(body is not None,
        "irq_entry.S pushes a well-formed frame and reuses irq_common")
require(irq_s.find("lapic_resched_entry:") > irq_s.find("lapic_test_ipi_entry:"),
        "reschedule entry is defined next to the other LAPIC entries")

resched_dispatch = irq_c.find("QM_LAPIC_RESCHED_VECTOR")
require(resched_dispatch >= 0, "irq.c dispatches the reschedule vector")
dispatch_body = irq_c[resched_dispatch:resched_dispatch + 1400]
require("qm_lapic_eoi_current_cpu()" in dispatch_body,
        "reschedule handler acknowledges the LAPIC (EOI)")
require(dispatch_body.find("qm_lapic_eoi_current_cpu()") <
        dispatch_body.find("task_reschedule_point()"),
        "EOI happens before a potential context switch")
require("qm_sched_cpu_consume_resched(" in dispatch_body,
        "reschedule handler clears the pending flag")
require("qm_sched_cpu_is_started(" in dispatch_body,
        "reschedule handler only switches on a CPU that started its scheduler")

require(re.search(
    r"if\s*\(!\s*qm_sched_cpu_is_started\(\s*logical_id\s*\)\s*\)\s*\n\s*return\s+QM_OK\s*;",
    sched) is not None,
        "reschedule sender does not IPI a CPU that is not running its scheduler")

print("LAPIC reschedule gate static regression test: PASS")
