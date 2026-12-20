#!/usr/bin/env python3
"""Keep Phase 3 runtime source markers and boot-test contracts synchronized."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MARKERS = (
    "[Ring 3] User process tasks configured: PASS.",
    "[Ring 3] Private PML4 and USER/RW/NX stacks: ready.",
    "[Ring 3] Private CR3 activated. Entering CPL3.",
    "[Ring 3] Checked write syscall via user-copy: PASS.",
    "[Ring 3] PIT preemption from CPL3 with dedicated RSP0 stack: PASS.",
    "[Ring 3] Basic privilege transition: PASS.",
    "[Ring 3] ELF process exit and page reclamation: PASS.",
    "[Usercopy] Recoverable supervisor page-fault copy fixup: PASS.",
    "Scheduler initialized (2 kernel tasks, 8 user task slots, per-CPU idle contexts).",
    "Starting unified preemptive task scheduler.",
    "[task A] running",
    "[task B] running",
)

KERNEL = (ROOT / "kernel/core/main.c").read_text(encoding="utf-8")
SCHEDULER = (ROOT / "sched/core/task.c").read_text(encoding="utf-8")
TASK_HEADER = (ROOT / "sched/core/task.h").read_text(encoding="utf-8")
IRQ = (ROOT / "arch/x86_64/interrupts/irq.c").read_text(encoding="utf-8")
SWITCH = (ROOT / "arch/x86_64/cpu/switch.S").read_text(encoding="utf-8")
RING3_ASM = (ROOT / "arch/x86_64/cpu/ring3_entry.S").read_text(encoding="utf-8")
RUNTIME = (ROOT / "kernel/core/process_runtime.c").read_text(encoding="utf-8")
UEFI = (ROOT / "boot/uefi/efi_main.c").read_text(encoding="utf-8")
BIOS1 = (ROOT / "boot/bios/qboot_stage1.S").read_text(encoding="utf-8")
BIOS2 = (ROOT / "boot/bios/qboot_stage2.S").read_text(encoding="utf-8")
USER_ACCESS = (ROOT / "kernel/core/user_access.c").read_text(encoding="utf-8")
SCHED_POLICY = (ROOT / "sched/policies/round_robin.c").read_text(encoding="utf-8")
AP_STARTUP = (ROOT / "arch/x86_64/smp/ap_startup.c").read_text(encoding="utf-8")
LAPIC = (ROOT / "arch/x86_64/apic/lapic.c").read_text(encoding="utf-8")
CPU_LOCAL = (ROOT / "arch/x86_64/smp/cpu_local.c").read_text(encoding="utf-8")

for task_name in ("task_a", "task_b"):
    marker = f"static void {task_name}(void)"
    if marker not in SCHEDULER:
        raise SystemExit(f"[FAIL] {task_name} body is missing")
    task_body = SCHEDULER.split(marker, 1)[1].split("\n}", 1)[0]
    if "task_yield()" in task_body:
        raise SystemExit(f"[FAIL] {task_name} still performs cooperative yielding")

if "task_preempt_timer_tick();" not in IRQ:
    raise SystemExit("[FAIL] PIT IRQ does not invoke the preemption scheduler")
if "qm_sched_round_robin_select_ready" not in SCHEDULER or "qm_sched_round_robin_quantum_expired" not in SCHEDULER:
    raise SystemExit("[FAIL] scheduler does not use the separately-tested round-robin policy")
if "qm_sched_round_robin_select_ready" not in SCHED_POLICY or "qm_sched_round_robin_quantum_expired" not in SCHED_POLICY:
    raise SystemExit("[FAIL] round-robin policy implementation is incomplete")
if "qm_x86_64_copy_from_user_raw" not in USER_ACCESS or "qm_x86_64_copy_to_user_raw" not in USER_ACCESS:
    raise SystemExit("[FAIL] user-copy self-test does not cover read and write fault fixups")
if "query_status = vm_query_page(probe" not in USER_ACCESS:
    raise SystemExit("[FAIL] user-copy self-test does not verify that its probe page is unmapped")
if "task_trampoline:\n    /* New tasks" not in SWITCH or "    sti\n" not in SWITCH:
    raise SystemExit("[FAIL] first-entry task trampoline does not enable interrupts")
if "#define RING3_USER_PROCESS_COUNT 2U" not in KERNEL:
    raise SystemExit("[FAIL] kernel does not prepare two independent user processes")
if "Two independent process address spaces prepared." not in KERNEL:
    raise SystemExit("[FAIL] independent process address spaces are not verified at boot")
if "TASK_PREEMPT_QUANTUM_TICKS" not in SCHEDULER or "TASK_READY" not in SCHEDULER:
    raise SystemExit("[FAIL] ready-state scheduler quantum is missing")
if "TASK_USER_FIRST_ID" not in TASK_HEADER or "interrupt_stack" not in TASK_HEADER:
    raise SystemExit("[FAIL] per-task user slot or interrupt stack is missing")
if "qm_lapic_send_ipi" not in LAPIC or "QM_LAPIC_IPI_INIT" not in LAPIC:
    raise SystemExit("[FAIL] LAPIC INIT/SIPI delivery is missing")
if "qm_ap_startup_one" not in AP_STARTUP or "QM_LAPIC_IPI_STARTUP" not in AP_STARTUP:
    raise SystemExit("[FAIL] bounded AP startup handshake is missing")
if "reschedule_pending" not in CPU_LOCAL or "runnable_count" not in CPU_LOCAL:
    raise SystemExit("[FAIL] per-CPU reschedule/runnable state is missing")
if "ring3_saved_kernel_rsp_ptr" not in RING3_ASM or "&task->ring3_kernel_rsp" not in SCHEDULER:
    raise SystemExit("[FAIL] per-task Ring 3 kernel continuation slot is missing")
if "qm_process_runtime_switch(qm_process_handle_t id)" not in RUNTIME:
    raise SystemExit("[FAIL] runtime address-space switching API is missing")
if "qm_process_runtime_switch" not in (ROOT / "tests/kernel/process_runtime_test.c").read_text(encoding="utf-8"):
    raise SystemExit("[FAIL] process-runtime switching has no host-test coverage")
if "qm_process_runtime_copy_from_user" not in KERNEL:
    raise SystemExit("[FAIL] write syscall is not routed through checked process user-copy")
if "#define QM_SYSCALL_WRITE 3U" not in (ROOT / "include/qmjy/syscall.h").read_text(encoding="utf-8"):
    raise SystemExit("[FAIL] checked write syscall ABI number is missing")
if "leaq user_blob_message(%rip), %rsi" not in RING3_ASM or "movl $3, %eax" not in RING3_ASM:
    raise SystemExit("[FAIL] Ring 3 smoke program does not exercise write syscall")
if "amount > requested" not in UEFI:
    raise SystemExit("[FAIL] UEFI file reader does not reject firmware over-reported read length")
if BIOS1.count("movb $3, disk_retries") != 1:
    raise SystemExit("[FAIL] BIOS Stage 1 bounded disk retry is missing")
if "movb $3, disk_retries" not in BIOS2 or "0xEDB88320" not in BIOS2:
    raise SystemExit("[FAIL] BIOS kernel read retry or CRC32 check is missing")

for marker in MARKERS:
    if marker not in KERNEL and marker not in SCHEDULER and marker not in RING3_ASM:
        raise SystemExit(f"[FAIL] Kernel output marker missing: {marker}")

SCRIPTS = (
    ROOT / "tools/qemu_boot_test.sh",
    ROOT / "tools/qboot/test_bios_boot.sh",
    ROOT / "tools/qboot/test_uefi_boot.sh",
)
for path in SCRIPTS:
    content = path.read_text(encoding="utf-8")
    for marker in MARKERS:
        if marker not in content:
            raise SystemExit(f"[FAIL] {path.relative_to(ROOT)} does not require marker: {marker}")
    print(f"[PASS] {path.relative_to(ROOT)} requires all Phase 3 runtime markers")

print("Phase 3 runtime and QBoot hardening marker contract: PASS")
