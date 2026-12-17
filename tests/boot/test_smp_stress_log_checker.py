#!/usr/bin/env python3
"""Self-test for tools/ci/check_smp_stress_log.py.

The stage 3 gate calls the stress-log checker and trusts its exit status, so the
checker itself has to be proven to reject broken runs.  These cases build
synthetic serial logs: one healthy run that must pass, and one log per failure
mode that must fail with the matching reason.

Nothing here claims the kernel works; it only proves the gate cannot report a
panic, an interleaved console, a stalled CPU, a lost wakeup or duplicate
execution as PASS.
"""

import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CHECKER = os.path.join(ROOT, "tools", "ci", "check_smp_stress_log.py")


def build_log(cpus=4, reports=4, mutate=None):
    lines = [
        "[KERNEL] Ordered initialization registry: PASS.",
        "[SMP] MADT parsed; CPUs=0x00000004 LAPIC physical=0x000000FEE00000",
        "[SMP] BSP LAPIC initialized.",
        "GDT and TSS initialized.",
        "[SMP] Scheduler-visible online CPUs: 0x%08x" % cpus,
    ]
    for cpu in range(1, cpus):
        lines.append("[SMP-SCHED] AP scheduler running on cpu=0x%08x" % cpu)
    lines.append("[SMP-STRESS] start workers=4 cpus=%d burst=32 report_ticks=200" % cpus)
    for seq in range(1, 5):
        for cpu in range(cpus):
            lines.append("[SMP-STRESS] hb cpu=0x%08x seq=%d task=%d"
                         % (cpu, seq, cpu % 4))
    for index in range(reports):
        for cpu in range(cpus):
            lines.append("[SMP-STRESS] cpu=0x%08x hb=%d lt=%d sw=%d"
                         % (cpu, (index + 1) * 10, (index + 1) * 200, (index + 1) * 7))
        lines.append(
            "[SMP-STRESS] report n=%d ticks=%d ipi=%d/0 mig=%d/2 block=%d wake=%d "
            "bad=0 dup=0 stale=1 wakeq=0 stall=0 ser=0 mask=0x00000000"
            % (index + 1, (index + 1) * 200, 100 + index, 50 + index,
               20 + index, 10 + index))
    if mutate is not None:
        lines = mutate(lines)
    return "\n".join(lines) + "\n"


class StressLogCheckerTest(unittest.TestCase):
    def run_checker(self, log, cpus=4):
        handle = tempfile.NamedTemporaryFile("w", suffix=".log", delete=False)
        try:
            handle.write(log)
            handle.close()
            return subprocess.run(
                [sys.executable, CHECKER, handle.name, str(cpus), "--min-reports", "3"],
                capture_output=True, text=True, check=False)
        finally:
            os.unlink(handle.name)

    def assert_rejected(self, log, expected, cpus=4):
        result = self.run_checker(log, cpus)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn(expected, result.stdout, result.stdout)

    def test_healthy_run_passes(self):
        result = self.run_checker(build_log())
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("[SMP STRESS CHECK PASS]", result.stdout)

    def test_panic_is_rejected(self):
        def mutate(lines):
            lines.append("KERNEL PANIC: unexpected exception")
            return lines

        self.assert_rejected(build_log(mutate=mutate), "fault line")

    def test_interleaved_line_is_rejected(self):
        def mutate(lines):
            lines.append("[SMP-STRES[SS] hb cpu=0x00000002 seq=9 task=1")
            return lines

        self.assert_rejected(build_log(mutate=mutate), "malformed")

    def test_firmware_escape_text_is_not_an_interleave(self):
        # OVMF prints bracket-heavy ESC sequences before the kernel starts; they
        # must not be mistaken for two CPUs writing into one line.
        def mutate(lines):
            return [
                "\x1b[2J\x1b[001;001H\x1b[02;01H\x1b[2J\x1b[09;001HBdsDxe: loading Boot0002 \"UEFI QEMU HARDDISK\"",
                "\x1b[01;01H\x1b[2J\x1b[001;001H",
            ] + lines

        result = self.run_checker(build_log(mutate=mutate))
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_firmware_escape_text_with_real_interleave_is_still_rejected(self):
        # Exempting the ESC-heavy firmware banner must not exempt kernel lines:
        # one real interleaved kernel line still fails next to the banner.
        def mutate(lines):
            return [
                "\x1b[2J\x1b[001;001H\x1b[02;01H\x1b[09;001HBdsDxe: loading Boot0002",
                "[SMP-STRES[SS] hb cpu=0x00000001 seq=3 task=1",
            ] + lines

        self.assert_rejected(build_log(mutate=mutate), "malformed")

    def test_truncated_stress_line_is_rejected(self):
        # A line that starts like a report but is cut mid-write must fail: a
        # half-written report can hide whatever counter it was about to print.
        def mutate(lines):
            out = []
            for line in lines:
                if line.startswith("[SMP-STRESS] report n=2"):
                    out.append("[SMP-STRESS] report n=2 ticks=400 ipi=19")
                else:
                    out.append(line)
            return out

        self.assert_rejected(build_log(mutate=mutate), "malformed")

    def test_missing_bound_heartbeat_is_rejected(self):
        def mutate(lines):
            return [line for line in lines
                    if not line.startswith("[SMP-STRESS] hb cpu=0x00000003")]

        self.assert_rejected(build_log(mutate=mutate), "heartbeats")

    def test_missing_ap_report_heartbeat_is_rejected(self):
        # Every AP must keep reporting heartbeats, not only show up once at
        # startup: dropping one AP's per-report lines must fail the run.
        def mutate(lines):
            return [line for line in lines
                    if not line.startswith("[SMP-STRESS] cpu=0x00000003 hb=")]

        self.assert_rejected(build_log(mutate=mutate), "reporter")

    def test_stalled_cpu_is_rejected(self):
        def mutate(lines):
            return [line.replace("stall=0", "stall=2") for line in lines]

        self.assert_rejected(build_log(mutate=mutate), "timer tick")

    def test_duplicate_execution_is_rejected(self):
        def mutate(lines):
            return [line.replace("bad=0", "bad=1") for line in lines]

        self.assert_rejected(build_log(mutate=mutate), "not READY")

    def test_lost_wakeup_is_rejected(self):
        def mutate(lines):
            return [line.replace("wakeq=0", "wakeq=3") for line in lines]

        self.assert_rejected(build_log(mutate=mutate), "run queue")

    def test_missing_ap_scheduler_entry_is_rejected(self):
        def mutate(lines):
            return [line for line in lines
                    if "AP scheduler running on cpu=0x00000002" not in line]

        self.assert_rejected(build_log(mutate=mutate), "never entered")

    def test_truncated_run_is_rejected(self):
        def mutate(lines):
            return lines[:8]

        self.assert_rejected(build_log(mutate=mutate), "stress harness never started")


if __name__ == "__main__":
    unittest.main(verbosity=2)
