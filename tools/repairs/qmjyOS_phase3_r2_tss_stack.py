#!/usr/bin/env python3
"""
qmjyOS Phase 3 R2:
Synchronize the x86_64 TSS RSP0 with the scheduler's current task.

The script is backup-first and refuses to patch when source anchors
do not match exactly. It does not commit or push changes.
"""

from pathlib import Path
from datetime import datetime, timezone
import os
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]

FILES = [
    "sched/core/task.c",
    "sched/core/task.h",
    "kernel/core/main.c",
    "tests/kernel/scheduler_aspace_test.c",
]


def fail(message):
    raise RuntimeError(message)


def replace_once(text, old, new, filename):
    count = text.count(old)
    if count != 1:
        fail(
            f"{filename}: expected exactly one patch anchor, "
            f"found {count}. No source files have been changed."
        )
    return text.replace(old, new, 1)


def prepare():
    for name in FILES:
        if not (ROOT / name).is_file():
            fail(f"Missing required source file: {name}")

    originals = {
        name: (ROOT / name).read_text(encoding="utf-8")
        for name in FILES
    }
    updated = dict(originals)

    # Public task-stack accessor.
    name = "sched/core/task.h"
    text = updated[name]
    declaration = "uint64_t task_kernel_stack_top(uint32_t task_id);"
    if declaration not in text:
        anchor = (
            "int task_set_address_space("
            "uint32_t task_id, vm_address_space_t *address_space);\n"
        )
        text = replace_once(
            text,
            anchor,
            anchor
            + "\n/* Top of the task-owned, aligned kernel stack. */\n"
            + declaration
            + "\n",
            name,
        )
    updated[name] = text

    # Scheduler-side stack selection.
    name = "sched/core/task.c"
    text = updated[name]

    marker = "QMJYOS_R2_TSS_RSP0_V1"
    if marker not in text:
        anchor = "static unsigned int current_index = 0;\n"
        addition = anchor + """
/* QMJYOS_R2_TSS_RSP0_V1 */
extern void qm_x86_64_tss_set_rsp0(uint64_t rsp0)
    __attribute__((weak));

static void task_activate_kernel_stack(const struct task *task)
{
    uintptr_t top;

    if (task == 0 || qm_x86_64_tss_set_rsp0 == 0)
        return;

    top = (uintptr_t)(task->stack + sizeof(task->stack));
    top &= ~(uintptr_t)0xFULL;
    qm_x86_64_tss_set_rsp0((uint64_t)top);
}

uint64_t task_kernel_stack_top(uint32_t task_id)
{
    uintptr_t top;

    if (task_id >= TASK_COUNT)
        return 0;

    top = (uintptr_t)(
        tasks[task_id].stack + sizeof(tasks[task_id].stack)
    );
    top &= ~(uintptr_t)0xFULL;
    return (uint64_t)top;
}
"""
        text = replace_once(text, anchor, addition, name)

        text = replace_once(
            text,
            "    current_index = 0; current_task = &tasks[0];\n",
            "    current_index = 0; current_task = &tasks[0];\n"
            "    task_activate_kernel_stack(current_task);\n",
            name,
        )

        text = replace_once(
            text,
            "    current_index = next_index;\n",
            "    task_activate_kernel_stack(next);\n"
            "    current_index = next_index;\n",
            name,
        )

        text = replace_once(
            text,
            "    switch_to(&bootstrap_ctx, current_task->ctx);\n",
            "    task_activate_kernel_stack(current_task);\n"
            "    switch_to(&bootstrap_ctx, current_task->ctx);\n",
            name,
        )

    updated[name] = text

    # TSS update function. Confirm the actual TSS symbol before patching.
    name = "kernel/core/main.c"
    text = updated[name]
    if "void qm_x86_64_tss_set_rsp0(uint64_t rsp0)" not in text:
        anchor = "struct tss_entry tss;\n"
        addition = anchor + """
/* Updated by the scheduler before switching to a task. */
void qm_x86_64_tss_set_rsp0(uint64_t rsp0)
{
    if (rsp0 == 0 || (rsp0 & 0xFULL) != 0)
        return;

    tss.rsp0 = rsp0;
}
"""
        text = replace_once(text, anchor, addition, name)
    updated[name] = text

    # Extend existing scheduler address-space test.
    name = "tests/kernel/scheduler_aspace_test.c"
    text = updated[name]

    if "R2_TSS_STACK_ASSERTIONS" not in text:
        stub = """void serial_puts(const char *text)
{
    (void)text;
}
"""
        stub_addition = """static uint64_t observed_tss_rsp0;

void qm_x86_64_tss_set_rsp0(uint64_t rsp0)
{
    observed_tss_rsp0 = rsp0;
}
"""
        # Insert only the test stub before main; do not duplicate serial_puts.
        main_anchor = "int main(void)\n{"
        main_addition = stub_addition + "\n" + main_anchor
        text = replace_once(text, main_anchor, main_addition, name)

        init_anchor = """    task_init();
"""
        init_addition = """    task_init();

    /* R2_TSS_STACK_ASSERTIONS */
    assert(task_kernel_stack_top(0) != 0);
    assert(task_kernel_stack_top(1) != 0);
    assert(task_kernel_stack_top(0) != task_kernel_stack_top(1));
    assert((task_kernel_stack_top(0) & 0xFULL) == 0);
    assert((task_kernel_stack_top(1) & 0xFULL) == 0);
    assert(task_kernel_stack_top(TASK_COUNT) == 0);
    assert(observed_tss_rsp0 == task_kernel_stack_top(0));
"""
        text = replace_once(text, init_anchor, init_addition, name)

        # Insert assertions after each successive task observation.
        search_from = 0
        for task_id in (1, 0, 1):
            anchor = (
                f"    assert(current_task != NULL && "
                f"current_task->id == {task_id}U);\n"
            )
            position = text.find(anchor, search_from)
            if position < 0:
                fail(
                    f"{name}: cannot locate task {task_id} "
                    "observation in sequence."
                )

            addition = (
                anchor +
                f"    assert(observed_tss_rsp0 == "
                f"task_kernel_stack_top({task_id}));\n"
            )
            text = (
                text[:position] +
                addition +
                text[position + len(anchor):]
            )
            search_from = position + len(addition)

    updated[name] = text
    return originals, updated


def main():
    try:
        originals, updated = prepare()
        changed = [
            name for name in FILES
            if originals[name] != updated[name]
        ]

        if not changed:
            print("[INFO] R2 TSS RSP0 patch already present.")
        else:
            stamp = datetime.now(timezone.utc).strftime(
                "%Y%m%dT%H%M%SZ"
            )
            backup_root = (
                ROOT / "build" / "phase3-unified-closeout"
                / "backups" / stamp
            )

            # Back up every changed file before writing anything.
            for name in changed:
                backup = backup_root / name
                backup.parent.mkdir(parents=True, exist_ok=True)
                backup.write_text(
                    originals[name], encoding="utf-8"
                )

            written = []
            try:
                for name in changed:
                    target = ROOT / name
                    temporary = target.with_name(
                        target.name + ".r2tmp"
                    )
                    temporary.write_text(
                        updated[name], encoding="utf-8"
                    )
                    os.replace(temporary, target)
                    written.append(name)
            except Exception:
                for name in reversed(written):
                    backup = backup_root / name
                    (ROOT / name).write_text(
                        backup.read_text(encoding="utf-8"),
                        encoding="utf-8",
                    )
                raise

            print(f"[APPLIED] {len(changed)} source files")
            print(f"[BACKUP] {backup_root}")
            for name in changed:
                print(f"  {name}")

        print("===== SCHEDULER ADDRESS-SPACE TEST =====")
        result = subprocess.run(
            ["make", "test-scheduler-aspace"],
            cwd=ROOT,
            check=False,
        )
        if result.returncode:
            print(
                "[FAIL] scheduler test returned "
                f"{result.returncode}"
            )
            return result.returncode

        print("[PASS] scheduler address-space test")
        print(
            "[NOTE] This is a host test, not yet proof of "
            "real Ring 3 interrupt-stack switching."
        )
        print("[NEXT] Do not commit or push yet.")
        return 0

    except Exception as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
