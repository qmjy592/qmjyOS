#!/usr/bin/env python3
"""Validate a qmjyOS SMP stress serial log.

The stress kernel prints, from more than one CPU at a time:

    [SMP-STRESS] start workers=<n> cpus=<n> burst=<n> report_ticks=<n>
    [SMP-STRESS] hb cpu=0x<cpu> seq=<seq> task=<worker>       (printed by the AP itself)
    [SMP-STRESS] cpu=0x<cpu> hb=<count>                        (reporter sample)
    [SMP-STRESS] report n=<n> ticks=<n> ipi=<sent>/<failed> mig=<ok>/<fail>
                 block=<n> wake=<n> bad=<n> dup=<n> stale=<n> wakeq=<n>
                 stall=<n> ser=<n> mask=0x<mask>

This checker refuses to call a run healthy unless the log is complete, every CPU
produced its own heartbeat lines with a strictly increasing sequence, no
invariant counter moved, no CPU missed a timer tick in a report window and no
line arrived interleaved with another CPU's bytes.

Exit code 0 means every assertion below held.  Anything else is a failure and
the reason is printed, so a gate can never treat a half-run as a pass.
"""

import argparse
import re
import sys

START_RE = re.compile(
    r"^\[SMP-STRESS\] start workers=(\d+) cpus=(\d+) burst=(\d+) report_ticks=(\d+)$")
HB_RE = re.compile(r"^\[SMP-STRESS\] hb cpu=0x([0-9A-Fa-f]{8}) seq=(\d+) task=(\d+)$")
SAMPLE_RE = re.compile(r"^\[SMP-STRESS\] cpu=0x([0-9A-Fa-f]{8}) hb=(\d+) lt=(\d+) sw=(\d+)$")
REPORT_RE = re.compile(
    r"^\[SMP-STRESS\] report n=(\d+) ticks=(\d+) ipi=(\d+)/(\d+) mig=(\d+)/(\d+) "
    r"block=(\d+) wake=(\d+) bad=(\d+) dup=(\d+) stale=(\d+) wakeq=(\d+) "
    r"stall=(\d+) ser=(\d+) mask=0x([0-9A-Fa-f]{8})$")
ONLINE_RE = re.compile(r"^\[SMP\] Scheduler-visible online CPUs: 0x([0-9A-Fa-f]{8})$")
AP_SCHED_RE = re.compile(r"^\[SMP-SCHED\] AP scheduler running on cpu=0x([0-9A-Fa-f]{8})$")
NESTED_TAG_RE = re.compile(r"\[[^\]\[]*\[")
FAULT_RE = re.compile(r"KERNEL PANIC|Exception:|Unknown interrupt|triple fault",
                      re.IGNORECASE)
# Index of the hex-encoded mask field in REPORT_RE.groups().
MASK_GROUP = 14


def is_kernel_line(line):
    """True for lines our kernel printed, as opposed to firmware console text."""
    if not line.startswith("["):
        return False
    if "\x1b" in line or "\033" in line:
        return False
    return True


def fail(message):
    print("[SMP STRESS CHECK FAIL] %s" % message)
    return 1


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("log")
    parser.add_argument("cpus", type=int)
    parser.add_argument("--min-reports", type=int, default=10)
    parser.add_argument("--min-heartbeats", type=int, default=3)
    args = parser.parse_args()

    try:
        with open(args.log, "r", encoding="utf-8", errors="replace") as handle:
            lines = [line.rstrip("\r\n") for line in handle]
    except OSError as error:
        return fail("cannot read %s: %s" % (args.log, error))

    faults = [(index, line) for index, line in enumerate(lines) if FAULT_RE.search(line)]
    if faults:
        index, line = faults[0]
        return fail("%d fault line(s); first at line %d: %r"
                    % (len(faults), index + 1, line[:160]))

    start = None
    for line in lines:
        match = START_RE.match(line)
        if match:
            start = tuple(int(value) for value in match.groups())
            break
    if start is None:
        return fail("stress harness never started (no '[SMP-STRESS] start' line)")
    workers, reported_cpus, burst, report_ticks = start
    if workers < 1:
        return fail("stress harness started with %d workers" % workers)
    if reported_cpus != args.cpus:
        return fail("stress harness saw %d CPUs, QEMU was given %d"
                    % (reported_cpus, args.cpus))
    if burst < 1 or report_ticks < 1:
        return fail("stress harness reported degenerate burst/report parameters")

    online = [int(value, 16) for line in lines
              for value in ONLINE_RE.findall(line)]
    if not online:
        return fail("scheduler online-CPU summary line is missing")
    if online[-1] != args.cpus:
        return fail("scheduler saw 0x%08x online CPUs, expected 0x%08x"
                    % (online[-1], args.cpus))

    entered = {int(value, 16) for line in lines
               for value in AP_SCHED_RE.findall(line)}
    for cpu in range(1, args.cpus):
        if cpu not in entered:
            return fail("AP logical CPU %d never entered its scheduler loop" % cpu)

    heartbeats = {cpu: [] for cpu in range(args.cpus)}
    samples = {cpu: [] for cpu in range(args.cpus)}
    malformed = []
    for index, line in enumerate(lines):
        # A second '[' before the first ']' is the signature of two CPUs writing
        # into the same line: "[SMP-SCHE[SD]MP-SCHED ...".  Only kernel lines can
        # show it: firmware output (OVMF prints ESC sequences such as
        # "\x1b[2J\x1b[001;001H") legitimately contains unbalanced brackets and
        # is not a console interleave.
        if is_kernel_line(line) and NESTED_TAG_RE.search(line):
            malformed.append((index + 1, line))
            continue
        if "SMP-STRESS" not in line and "SMP-STRES" not in line:
            continue
        sample = SAMPLE_RE.match(line)
        if sample is not None:
            samples[int(sample.group(1), 16)].append(int(sample.group(2)))
            continue
        if START_RE.match(line) or REPORT_RE.match(line):
            continue
        match = HB_RE.match(line)
        if match:
            heartbeats[int(match.group(1), 16)].append(int(match.group(2)))
            continue
        malformed.append((index + 1, line))
    if malformed:
        index, line = malformed[0]
        return fail("%d malformed SMP-STRESS line(s) (interleaved or truncated); "
                    "first at line %d: %r" % (len(malformed), index + 1, line[:160]))

    for cpu in range(args.cpus):
        sequence = heartbeats[cpu]
        if len(sequence) < args.min_heartbeats:
            return fail("CPU %d printed %d of its own heartbeats (need >= %d)"
                        % (cpu, len(sequence), args.min_heartbeats))
        for previous, current in zip(sequence, sequence[1:]):
            if current <= previous:
                return fail("CPU %d heartbeat sequence is not strictly increasing "
                            "(%d then %d): the console lost or duplicated a line"
                            % (cpu, previous, current))

    # The reporter samples are per-CPU heartbeat counters, not just decoration:
    # a CPU whose counter never appears, or never advances, is a silent stall
    # even when its "hb cpu=" lines all arrived.
    for cpu in range(args.cpus):
        sequence = samples[cpu]
        if not sequence:
            return fail("CPU %d never printed a reporter heartbeat sample" % cpu)
        for previous, current in zip(sequence, sequence[1:]):
            if current <= previous:
                return fail("CPU %d reporter heartbeat did not advance (%d then %d)"
                            % (cpu, previous, current))

    reports = []
    for line in lines:
        match = REPORT_RE.match(line)
        if match:
            groups = match.groups()
            reports.append([int(value, 16) if index == MASK_GROUP else int(value)
                            for index, value in enumerate(groups)])
    if len(reports) < args.min_reports:
        return fail("only %d stress report(s) (need >= %d): the reporter starved, "
                    "which is a deadlock or a stalled timer"
                    % (len(reports), args.min_reports))

    for previous, current in zip(reports, reports[1:]):
        if current[0] != previous[0] + 1:
            return fail("stress report numbering jumped from %d to %d"
                        % (previous[0], current[0]))
        if current[1] <= previous[1]:
            return fail("timer ticks did not advance between reports %d and %d"
                        % (previous[0], current[0]))

    (_, _, ipi_sent, ipi_failed, mig_ok, mig_failed, blocks, wakes, bad, dup,
     stale, wake_requeue, stalls, serial_skips, mask) = reports[-1]

    if bad:
        return fail("%d task(s) were dispatched while not READY (duplicate or "
                    "blocked execution)" % bad)
    if dup:
        return fail("%d task(s) were queued twice" % dup)
    if wake_requeue:
        return fail("%d wakeup(s) could not be placed on a full run queue"
                    % wake_requeue)
    if stalls:
        return fail("%d report window(s) had a CPU whose timer tick did not "
                    "advance" % stalls)
    if serial_skips:
        return fail("%d console write(s) gave up on the console lock" % serial_skips)
    if mask:
        return fail("final report still flags stalled CPUs in mask 0x%08x" % mask)
    for name, value in (("reschedule IPIs", ipi_sent), ("successful migrations", mig_ok),
                        ("block calls", blocks), ("cross-CPU wakes", wakes)):
        if value == 0:
            return fail("the stress run never exercised %s" % name)

    print("[SMP STRESS CHECK] workers=%d cpus=%d reports=%d heartbeats=%s"
          % (workers, reported_cpus, len(reports),
             ",".join(str(len(heartbeats[cpu])) for cpu in range(args.cpus))))
    print("[SMP STRESS CHECK] ipi=%d/%d mig=%d/%d block=%d wake=%d stale=%d"
          % (ipi_sent, ipi_failed, mig_ok, mig_failed, blocks, wakes, stale))
    print("[SMP STRESS CHECK] bad=%d dup=%d wakeq=%d stall=%d ser=%d mask=0x%08x"
          % (bad, dup, wake_requeue, stalls, serial_skips, mask))
    print("[SMP STRESS CHECK PASS] no faults, no lost wakeups, no duplicate "
          "execution, no stalled CPU, every line intact")
    return 0


if __name__ == "__main__":
    sys.exit(main())
