#ifdef VM_HOST_TEST
#include <stdlib.h>
#endif
#include "task.h"
#include "../policies/round_robin.h"
#include "serial.h"
#include "qmjy/process_runtime.h"
#include "qmjy/process.h"
#include "qmjy/error.h"
#include "qmjy/smp.h"
#include "qmjy/task.h"
#include "run_queue.h"
#include "sched_cpu.h"
#include "sched_stress.h"

extern void switch_to(struct context **old_ctx, struct context *new_ctx);
extern void task_trampoline(void);
extern void ring3_enter(uint64_t user_rsp, uint64_t user_rip);
extern uint64_t *ring3_saved_kernel_rsp_ptr;
extern void qm_x86_64_tss_set_rsp0(uint64_t rsp0)
    __attribute__((weak));

static __attribute__((noreturn)) void task_halt(void);
static void task_serial_hex32(uint32_t value);

/*
 * Optional SMP stress instrumentation.  The counters live in sched_stress.c,
 * which is only linked into SMP_STRESS=1 kernels, so these are weak: in every
 * other build the hook compiles to nothing and the scheduler is unchanged.
 */
#if defined(QM_SMP_STRESS)
extern void qm_smp_stress_note_bad_dequeue(void) __attribute__((weak));
extern void qm_smp_stress_note_dup_enqueue(void) __attribute__((weak));
extern void qm_smp_stress_note_stale_home(void) __attribute__((weak));
extern void qm_smp_stress_note_wake_requeue_failed(void) __attribute__((weak));
#define QM_SMP_STRESS_HOOK(fn)      \
    do {                            \
        if (fn != 0)                \
            fn();                   \
    } while (0)
#else
#define QM_SMP_STRESS_HOOK(fn) \
    do {                       \
    } while (0)
#endif

static struct task tasks[TASK_COUNT];
static struct task idle_tasks[QM_SCHED_MAX_CPUS];
struct task *current_task = 0;
static unsigned int cpu_index[QM_SCHED_MAX_CPUS];
static uint32_t task_quantum_elapsed = 0;
static uint64_t scheduler_ticks = 0;
static volatile uint64_t cpl3_preemption_count = 0;
static int scheduler_started = 0;
static volatile uint32_t g_ap_sched_ready = 0;
static volatile uint64_t g_smp_demo_runs[QM_SCHED_MAX_CPUS];

/*
 * The task table is shared between the owner CPU that runs a task and any CPU
 * that wakes it.  Reads of a single task state stay lock-free, but every state
 * transition and every ready-queue ownership change happens under this table
 * lock with local interrupts disabled on the caller's CPU.
 */
static qm_spinlock_t g_task_table_lock = QM_SPINLOCK_INITIALIZER;

static uintptr_t task_irq_save(void)
{
#ifdef VM_HOST_TEST
    return 0;
#else
    uintptr_t flags;
    __asm__ volatile("pushfq; popq %0; cli"
                     : "=r"(flags) :: "memory");
    return flags;
#endif
}

static void task_irq_restore(uintptr_t flags)
{
#ifndef VM_HOST_TEST
    if ((flags & (1UL << 9)) != 0)
        __asm__ volatile("sti" ::: "memory");
#else
    (void)flags;
#endif
}

static uintptr_t task_lock_acquire(void)
{
    uintptr_t irq_flags = task_irq_save();
    qm_spin_lock(&g_task_table_lock);
    return irq_flags;
}

static void task_lock_release(uintptr_t irq_flags)
{
    qm_spin_unlock(&g_task_table_lock);
    task_irq_restore(irq_flags);
}

static uint32_t task_local_cpu_id(void)
{
    return qm_sched_cpu_logical_id();
}

static uint32_t task_ready_cpu_id(void)
{
    return qm_sched_cpu_logical_id();
}

static struct task *task_current_local(void)
{
    uint32_t cpu_id = task_local_cpu_id();
    struct task *task = (struct task *)qm_sched_cpu_current_task(cpu_id);

    if (task != NULL)
        return task;
    /*
     * Only the boot CPU has a legacy global mirror.  Falling back to it on an
     * application processor would hand the AP the BSP's running task, which is
     * how a cross-core reschedule could switch the wrong context on the wrong
     * CPU.
     */
    return (cpu_id == 0U) ? current_task : NULL;
}

static void task_set_current_local(struct task *task)
{
    (void)qm_sched_cpu_set_current(task_local_cpu_id(), (void *)task);
    if (task_local_cpu_id() == 0U)
        current_task = task;
}

/*
 * Lock ordering (contract for the whole scheduler):
 *
 *   g_task_table_lock  ->  per-CPU run-queue lock  ->  nothing
 *
 * The table lock is always taken first and always with local interrupts
 * disabled; run-queue locks are only taken from inside it.  No path takes the
 * table lock while holding a run-queue lock, so the two can never deadlock.
 * switch_to() is never called with a lock held: a context switch suspends the
 * caller, so holding the table lock across it would wedge every other CPU.
 */

/* Caller must hold g_task_table_lock. */
static qm_status_t task_ready_enqueue_locked(struct task *task)
{
    if (task == NULL || task->home_cpu >= QM_SCHED_MAX_CPUS)
        return QM_ERR_INVALID;
    if (task->queued != 0U) {
        QM_SMP_STRESS_HOOK(qm_smp_stress_note_dup_enqueue);
        /*
         * A second enqueue attempt for a task that is already queued is
         * suppressed (the queue keeps exactly one entry), but it still means a
         * caller believed the task was not queued.  Attribute it instead of
         * hiding it: the stress checker fails the run on dup != 0, so the id,
         * state and home CPU below are what identifies the offending path.
         */
        serial_line_begin();
        serial_puts("[SMP-DUP] task=");
        task_serial_hex32(task->id);
        serial_puts(" state=");
        task_serial_hex32((uint32_t)task->state);
        serial_puts(" home=");
        task_serial_hex32(task->home_cpu);
        serial_puts(" cpu=");
        task_serial_hex32(task_local_cpu_id());
        serial_puts("\n");
        serial_line_end();
        return QM_OK;
    }
    if (qm_sched_cpu_enqueue(task->home_cpu, (void *)task) != QM_OK)
        return QM_ERR_NO_SPACE;
    task->queued = 1U;
    return QM_OK;
}

/* Caller must hold g_task_table_lock. */
static void task_ready_wake_locked(struct task *task)
{
    task->wake_tick = 0U;
    task->state = TASK_READY;
    if (task_ready_enqueue_locked(task) == QM_OK) {
        (void)qm_sched_cpu_resched(task->home_cpu);
        return;
    }
    /*
     * The target run queue was full, so the wakeup could not be placed.  Do not
     * leave the task READY but unqueued: nothing would ever dispatch it and the
     * wakeup would be lost for good.  Put it back to BLOCKED with the wake
     * pending so the next wake (or the next park attempt) still sees it, and
     * count the event so a stress run can prove it never happens silently.
     */
    task->state = TASK_BLOCKED;
    task->wake_pending = 1U;
    QM_SMP_STRESS_HOOK(qm_smp_stress_note_wake_requeue_failed);
}

/* Caller must hold g_task_table_lock. */
static qm_status_t task_ready_dequeue_locked(uint32_t cpu_id,
                                             struct task **out_task)
{
    void *raw = NULL;

    if (out_task == NULL)
        return QM_ERR_INVALID;
    *out_task = NULL;
    if (qm_sched_cpu_dequeue(cpu_id, &raw) != QM_OK || raw == NULL)
        return QM_ERR_NOT_FOUND;
    *out_task = (struct task *)raw;
    (*out_task)->queued = 0U;
    return QM_OK;
}

static uint64_t task_stack_top(const uint8_t *stack, uint32_t size)
{
    uintptr_t top = (uintptr_t)(stack + size);
    top &= ~(uintptr_t)0xFULL;
    return (uint64_t)top;
}

static void task_activate_kernel_stack(const struct task *task)
{
    uint64_t top;

    if (task == 0)
        return;
    top = task_stack_top(task->interrupt_stack,
                         (uint32_t)sizeof(task->interrupt_stack));
    if (qm_x86_64_tss_set_rsp0 != 0)
        qm_x86_64_tss_set_rsp0(top);
    ring3_saved_kernel_rsp_ptr =
        (uint64_t *)(uintptr_t)&task->ring3_kernel_rsp;
    (void)qm_smp_cpu_local_set_current_task((void *)task);
}

uint64_t task_kernel_stack_top(uint32_t task_id)
{
    if (task_id >= TASK_COUNT)
        return 0;
    return task_stack_top(tasks[task_id].interrupt_stack,
                          (uint32_t)sizeof(tasks[task_id].interrupt_stack));
}

uint64_t task_current_process_id(void)
{
    struct task *task = task_current_local();
    return task != 0 ? task->process_id : 0;
}

uint32_t task_current_id(void)
{
    struct task *task = task_current_local();
    return task != 0 ? task->id : TASK_INVALID_ID;
}

task_state_t task_get_state(uint32_t task_id)
{
    if (task_id >= TASK_COUNT)
        return TASK_UNUSED;
    return tasks[task_id].state;
}

/*
 * These two demo tasks used to print every 100000 iterations, which on four
 * CPUs produced roughly fifteen hundred lines per second and pushed the console
 * to its limit — the interleaving it caused then hid the per-AP heartbeat
 * evidence.  One line per second per task keeps the liveness proof without
 * saturating COM1, and yielding instead of spinning keeps the run queues fair.
 */
static void task_demo_loop(const char *message)
{
    uint64_t last_print = 0U;

    for (;;) {
        uint64_t now = task_scheduler_ticks();

        if (now - last_print >= 100U) {
            last_print = now;
            serial_line_begin();
            serial_puts(message);
            serial_line_end();
        }
        task_yield();
    }
}

static void task_a(void)
{
    task_demo_loop("[task A] running\n");
}

static void task_b(void)
{
    task_demo_loop("[task B] running\n");
}

static void task_idle(void)
{
    for (;;) {
#if defined(VM_HOST_TEST)
        /* Host tests must never execute privileged x86 idle instructions. */
        #if defined(__x86_64__) || defined(__i386__)
        __asm__ volatile("pause" ::: "memory");
#else
        __asm__ volatile("yield" ::: "memory");
#endif
#else
        __asm__ volatile("sti; hlt" ::: "memory");
#endif
    }
}

static void task_user_process(void)
{
    struct task *task = task_current_local();

    if (task == 0 || task->process_id == 0 ||
        task->user_stack_pointer == 0 ||
        task->user_entry == 0)
        task_exit();
    serial_puts("[Ring 3] Private CR3 activated. Entering CPL3.\n");
    ring3_enter(task->user_stack_pointer, task->user_entry);
    serial_puts("[Ring 3] Basic privilege transition: PASS.\n");
    task_exit();
}

static void task_dynamic_kernel_entry(void)
{
    struct task *task = task_current_local();
    if (task == 0 || task->kernel_entry == 0 ||
        task->kernel_group_id == 0 || task->thread_handle == 0)
        task_halt();
    task->kernel_entry(task->kernel_argument);
    (void)qm_thread_exit(0);
    task_halt();
}

static void task_init_one(struct task *task, unsigned int id,
                          void (*entry)(void), task_state_t state)
{
    uint64_t *sp;
    uint64_t top = task_stack_top(task->stack,
                                  (uint32_t)sizeof(task->stack));

    sp = (uint64_t *)(uintptr_t)top;
    *(--sp) = (uint64_t)(uintptr_t)task_exit;
    *(--sp) = (uint64_t)(uintptr_t)task_trampoline;
    *(--sp) = 0; /* rbp */
    *(--sp) = 0; /* rbx */
    *(--sp) = (uint64_t)(uintptr_t)entry; /* r12: initial entry */
    *(--sp) = 0; /* r13 */
    *(--sp) = 0; /* r14 */
    *(--sp) = 0; /* r15 */

    task->ctx = (struct context *)sp;
    task->id = id;
    task->state = state;
    task->switches = 0;
    task->address_space = 0;
    task->process_id = 0;
    task->user_stack_pointer = 0;
    task->user_entry = 0;
    task->ring3_kernel_rsp = 0;
    task->wake_tick = 0;
    task->wake_pending = 0U;
    task->kernel_entry = 0;
    task->kernel_argument = 0;
    task->kernel_group_id = 0;
    task->thread_handle = 0;
    task->priority = 0;
    task->home_cpu = 0U;
}

static int task_activate_address_space(const struct task *task)
{
    qm_status_t runtime_status;
    if (task == 0)
        return VM_ERR_ARGUMENT;

    if (task->process_id != 0) {
        runtime_status = qm_process_runtime_switch(task->process_id);
        return runtime_status == QM_OK ? VM_OK : VM_ERR_CORRUPT;
    }

    /*
     * Kernel tasks all run on the kernel address space, and the process runtime
     * below tracks one "current" record process for the whole machine.  Calling
     * it for a kernel task on an AP made the global record and the live CR3
     * disagree as soon as several CPUs switched concurrently, which failed the
     * switch and stalled AP dispatch under -smp 4 with a flood of
     * "address-space/runtime switch failed".  Compare the live root instead: it
     * is per-CPU by construction, and an AP already running the kernel root
     * needs no CR3 write at all.
     */
    if (task->address_space == 0) {
        /*
         * The process runtime keeps one machine-wide "current record", and it
         * is owned by the CPU that runs user processes (BSP; user tasks are
         * pinned there by task_configure_user_process/task_migrate).  Only that
         * CPU may retire the record, and it must do so through the runtime so
         * the record, the live CR3 and the process state move together.
         *
         * APs never hold a user record: they only ever run kernel tasks, so
         * comparing the live root is enough and touches no global state.  Doing
         * the compare-only shortcut on the BSP as well was the Ring 3
         * regression: the user record stayed "current" while the kernel task
         * ran, and the next user switch failed the record-vs-CR3 check and
         * discarded the process.
         */
        if (task_local_cpu_id() == 0U) {
            /*
             * Retire the user record without touching the process state.  A
             * preempted process is still RUNNING; marking it READY here is what
             * made switch(0) fail with QM_ERR_STATE, roll the CR3 back to the
             * user root and get the user task discarded.
             */
            runtime_status = qm_process_runtime_leave_kernel();
            if (runtime_status != QM_OK)
                return VM_ERR_CORRUPT;
            if (vm_current_root_physical() == vm_root_physical())
                return VM_OK;
            return VM_ERR_CORRUPT;
        }
        if (vm_current_root_physical() == vm_root_physical())
            return VM_OK;
        return vm_activate();
    }

    runtime_status = qm_process_runtime_switch(0);
    if (runtime_status != QM_OK)
        return VM_ERR_CORRUPT;
    return vm_address_space_activate(task->address_space);
}

int task_set_address_space(uint32_t task_id,
                           vm_address_space_t *address_space)
{
    uintptr_t irq_flags = task_lock_acquire();
    if (task_id >= TASK_COUNT || tasks[task_id].process_id != 0 ||
        tasks[task_id].state == TASK_DEAD ||
        tasks[task_id].state == TASK_BLOCKED) {
        task_lock_release(irq_flags);
        return -1;
    }
    tasks[task_id].address_space = address_space;
    task_lock_release(irq_flags);
    return 0;
}

int task_configure_user_process(uint32_t task_id, uint64_t process_id,
                                uint64_t user_stack_pointer,
                                uint64_t user_entry)
{
    struct task *task;
    uint32_t i;
    uintptr_t irq_flags = task_lock_acquire();
    if (!scheduler_started || task_id < TASK_USER_FIRST_ID ||
        task_id >= TASK_COUNT || process_id == 0 ||
        user_stack_pointer == 0 || user_entry == 0) {
        task_lock_release(irq_flags);
        return -1;
    }
    task = &tasks[task_id];
    if (task->state != TASK_UNUSED && task->state != TASK_DEAD) {
        task_lock_release(irq_flags);
        return -1;
    }
    /* A process must have exactly one scheduler task owner. */
    for (i = TASK_USER_FIRST_ID; i < TASK_COUNT; ++i) {
        if (i != task_id && tasks[i].process_id == process_id &&
            tasks[i].state != TASK_UNUSED && tasks[i].state != TASK_DEAD) {
            task_lock_release(irq_flags);
            return -1;
        }
    }

    task_init_one(task, task_id, task_user_process, TASK_READY);
    task->process_id = process_id;
    task->user_stack_pointer = user_stack_pointer;
    task->user_entry = user_entry;
    /*
     * User processes are pinned to the boot CPU for this stage: the process
     * runtime tracks a single machine-wide current record, so a user task must
     * never be dispatched on an AP whose kernel-task switches do not maintain
     * that record.  task_migrate() rejects moving a process task off CPU 0.
     */
    task->home_cpu = 0U;
    task->queued = 0U;
    (void)task_ready_enqueue_locked(task);
    task_lock_release(irq_flags);
    return 0;
}

int task_spawn_user_process(uint64_t process_id, uint32_t *out_task_id)
{
    qm_process_runtime_info_t info;
    uint32_t i;

    if (!scheduler_started || process_id == 0 || out_task_id == 0 ||
        qm_process_runtime_query(process_id, &info) != QM_OK ||
        info.state != QM_PROCESS_READY || info.entry == 0 ||
        info.user_stack_pointer == 0)
        return -1;

    for (i = TASK_USER_FIRST_ID; i < TASK_COUNT; ++i) {
        if (tasks[i].state == TASK_UNUSED || tasks[i].state == TASK_DEAD) {
            if (task_configure_user_process(i, process_id,
                    info.user_stack_pointer, info.entry) != 0)
                return -1;
            *out_task_id = i;
            return 0;
        }
    }
    return -1;
}

static int task_find_ready(uint32_t cpu_id, unsigned int after_index)
{
    uint8_t states[TASK_COUNT];
    unsigned int i;

    for (i = 0; i < TASK_COUNT; ++i)
        states[i] = (tasks[i].state == TASK_READY &&
                     tasks[i].home_cpu == cpu_id)
            ? (uint8_t)TASK_READY : (uint8_t)TASK_UNUSED;

    return qm_sched_round_robin_select_ready(
        states, TASK_COUNT, after_index, (uint8_t)TASK_READY);
}

static uint32_t *task_quantum_slot(void)
{
    qm_sched_cpu_t *cpu = qm_sched_cpu(task_local_cpu_id());
    if (cpu == 0)
        return &task_quantum_elapsed;
    return &cpu->quantum_elapsed;
}

/*
 * Called with interrupts disabled (from an interrupt gate or a task state API).
 * Every state transition, ready-queue insertion/removal and the current-task
 * publication happen atomically under the table lock, so a concurrent
 * task_migrate() either completes before the dispatch or is rejected because
 * the task is already RUNNING.
 */
static int task_switch_to_ready(task_state_t old_state)
{
    uint32_t cpu_id = task_local_cpu_id();
    struct task *old;
    struct task *idle = &idle_tasks[cpu_id];
    struct task *next;
    uint32_t *quantum = task_quantum_slot();
    int next_index;
    int old_index;
    int old_is_idle;
    uintptr_t irq_flags;

    irq_flags = task_lock_acquire();
    old = task_current_local();
    if (old == 0) {
        task_lock_release(irq_flags);
        return -1;
    }
    old_index = (int)cpu_index[cpu_id];
    old_is_idle = old == idle;

    /*
     * Wakeup handshake: a remote CPU can wake this task between the moment it
     * decided to block and the moment it parks.  Consume that wake here and
     * keep running, otherwise the wakeup would be dropped.
     */
    if (old_state == TASK_BLOCKED && old->wake_pending != 0U) {
        old->wake_pending = 0U;
        old->wake_tick = 0U;
        old->state = TASK_RUNNING;
        /*
         * A waker that saw BLOCKED already put this task back on its run queue
         * (task_ready_wake_locked).  Consuming the wake means the task keeps
         * running, so that queue entry is now stale: leaving it behind made the
         * task queued while RUNNING, and the next yield enqueued it a second
         * time (the "N task(s) were queued twice" stress failures).
         */
        if (old->queued != 0U) {
            (void)qm_sched_cpu_remove(old->home_cpu, (void *)old);
            old->queued = 0U;
        }
        task_lock_release(irq_flags);
        return 0;
    }

    next_index = task_find_ready(cpu_id, cpu_index[cpu_id]);
    if (next_index < 0) {
        /* Nothing runnable: an idle context simply keeps running. */
        old->state = TASK_RUNNING;
        *quantum = 0U;
        task_lock_release(irq_flags);
        return 0;
    }
    next = &tasks[(unsigned int)next_index];
    if (next == old) {
        old->state = TASK_RUNNING;
        *quantum = 0U;
        task_lock_release(irq_flags);
        return 0;
    }

    if (old_is_idle)
        old->state = TASK_RUNNING; /* idle is RUNNING exactly while it executes */
    else {
        old->state = old_state;
        if (old_state == TASK_READY)
            (void)task_ready_enqueue_locked(old);
    }
    next->state = TASK_RUNNING;
    (void)qm_sched_cpu_remove(cpu_id, next);
    next->queued = 0U;
    old->switches++;
    cpu_index[cpu_id] = (unsigned int)next_index;
    task_set_current_local(next);
    (void)qm_sched_cpu_note_switch(cpu_id);
    *quantum = 0U;

    /* Drop the lock first so other CPUs are never blocked by a suspended
       context; local interrupts stay off until this context resumes. */
    qm_spin_unlock(&g_task_table_lock);

    if (task_activate_address_space(next) != VM_OK) {
        uintptr_t restore_flags;

        /*
         * The switch never happened, so put the CPU back on the context that is
         * actually executing instead of leaving current pointing at a task that
         * was never entered.  Discard the unusable task and keep this CPU
         * scheduling; printing a line per yield here is what turned one bad
         * task into a console flood that buried every other symptom.
         */
        restore_flags = task_lock_acquire();
        next->state = TASK_DEAD;
        if (old->queued != 0U) {
            (void)qm_sched_cpu_remove(cpu_id, old);
            old->queued = 0U;
        }
        old->state = TASK_RUNNING;
        if (old->switches != 0U)
            old->switches--;
        cpu_index[cpu_id] = (unsigned int)old_index;
        task_set_current_local(old);
        task_lock_release(restore_flags);
        task_irq_restore(irq_flags);
        serial_line_begin();
        serial_puts("Scheduler: task address-space activation failed; task discarded.\n");
        serial_line_end();
        return 0;
    }
    task_activate_kernel_stack(next);
    switch_to(&old->ctx, next->ctx);
    /* Resumes when this context is scheduled again. */
    task_irq_restore(irq_flags);
    return 1;
}

/*
 * Timeout wakeups.  Runs from the BSP timer tick; the table lock keeps it from
 * racing with a remote task_wake_task() on the same task, which is what used to
 * allow duplicate queue entries and duplicate execution.
 */
static void task_wake_expired(void)
{
    uint32_t i;
    uint64_t now;
    uintptr_t irq_flags;

    irq_flags = task_lock_acquire();
    now = __atomic_load_n(&scheduler_ticks, __ATOMIC_ACQUIRE);
    for (i = 0; i < TASK_COUNT; ++i) {
        struct task *task = &tasks[i];
        if (task->state != TASK_BLOCKED || task->wake_tick == 0U)
            continue;
        if ((int64_t)(now - task->wake_tick) < 0)
            continue;
        if (task->process_id != 0 &&
            qm_process_runtime_wake(task->process_id) != QM_OK)
            continue;
        task_ready_wake_locked(task);
    }
    task_lock_release(irq_flags);
}

void task_init(void)
{
    unsigned int i;
    uint32_t online_cpus;
    qm_sched_cpu_init_all();
    for (i = 0; i < TASK_COUNT; ++i) {
        tasks[i].ctx = 0;
        tasks[i].id = i;
        tasks[i].state = TASK_UNUSED;
        tasks[i].switches = 0;
        tasks[i].address_space = 0;
        tasks[i].process_id = 0;
        tasks[i].user_stack_pointer = 0;
        tasks[i].user_entry = 0;
        tasks[i].ring3_kernel_rsp = 0;
        tasks[i].wake_tick = 0;
        tasks[i].wake_pending = 0U;
        tasks[i].home_cpu = 0U;
        tasks[i].queued = 0U;
    }
    for (i = 0U; i < QM_SCHED_MAX_CPUS; ++i) {
        task_init_one(&idle_tasks[i], TASK_INVALID_ID, task_idle, TASK_READY);
        idle_tasks[i].home_cpu = i;
        idle_tasks[i].queued = 0U;
        (void)qm_sched_cpu_set_idle(i, (void *)&idle_tasks[i]);
        cpu_index[i] = 0U;
    }
    task_init_one(&tasks[0], 0, task_a, TASK_READY);
    task_init_one(&tasks[1], 1, task_b, TASK_READY);
    tasks[1].queued = 0U;
    (void)task_ready_enqueue_locked(&tasks[1]);
    task_set_current_local(&tasks[0]);
    tasks[0].state = TASK_RUNNING;
    task_quantum_elapsed = 0;
    __atomic_store_n(&scheduler_ticks, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&cpl3_preemption_count, 0U, __ATOMIC_RELEASE);
    scheduler_started = 1;
    (void)qm_sched_cpu_set_started(0U);
    task_activate_kernel_stack(task_current_local());
    serial_puts("Scheduler initialized (2 kernel tasks, 8 user task slots, per-CPU idle contexts).\n");
    /*
     * task_init() runs after SMP bring-up, but qm_sched_cpu_init_all() has just
     * cleared every per-CPU record.  Re-derive CPU availability from the
     * platform registry; otherwise every AP looks offline to the scheduler and
     * nothing can ever be migrated onto one.
     */
    online_cpus = qm_sched_cpu_sync_online();
    serial_line_begin();
    serial_puts("[SMP] Scheduler-visible online CPUs: ");
    task_serial_hex32(online_cpus);
    serial_puts("\n");
    serial_line_end();
}

static __attribute__((noreturn)) void task_halt(void)
{
#ifdef VM_HOST_TEST
    abort();
#else
    for (;;) {
        __asm__ volatile("cli; hlt" ::: "memory");
    }
#endif
}

void task_yield(void)
{
    uintptr_t irq_flags = task_irq_save();
    struct task *task = task_current_local();
    if (task == 0 || task->state != TASK_RUNNING) {
        task_irq_restore(irq_flags);
        return;
    }
    (void)task_switch_to_ready(TASK_READY);
    /* Runs when this task is next resumed, restoring its own prior IF state. */
    task_irq_restore(irq_flags);
}

int task_block_current(void)
{
    struct task *task;
    uintptr_t irq_flags = task_irq_save();
    int switch_status;

    task = task_current_local();
    if (!scheduler_started || task == 0 ||
        task == &idle_tasks[task_local_cpu_id()] ||
        task->state != TASK_RUNNING) {
        task_irq_restore(irq_flags);
        return -1;
    }
    if (task->wake_pending != 0U) {
        task->wake_pending = 0U;
        task_irq_restore(irq_flags);
        return 0;
    }
    if (task->process_id != 0 &&
        qm_process_runtime_block_current() != QM_OK) {
        task_irq_restore(irq_flags);
        return -1;
    }
    task->wake_tick = 0;
    /* The transition itself happens under the table lock inside the switch
       helper, together with the wake_pending handshake. */
    switch_status = task_switch_to_ready(TASK_BLOCKED);
    task_irq_restore(irq_flags);
    return switch_status < 0 ? -1 : 0;
}

int task_sleep_current(uint64_t ticks)
{
    struct task *task;
    uintptr_t irq_flags;
    int switch_status;
    uint64_t now;

    if (ticks == 0) {
        task_yield();
        return 0;
    }
    irq_flags = task_irq_save();
    task = task_current_local();
    if (!scheduler_started || task == 0 ||
        task == &idle_tasks[task_local_cpu_id()] ||
        task->state != TASK_RUNNING ||
        UINT64_MAX - __atomic_load_n(&scheduler_ticks, __ATOMIC_ACQUIRE) < ticks) {
        task_irq_restore(irq_flags);
        return -1;
    }
    if (task->process_id != 0 &&
        qm_process_runtime_block_current() != QM_OK) {
        task_irq_restore(irq_flags);
        return -1;
    }
    now = __atomic_load_n(&scheduler_ticks, __ATOMIC_ACQUIRE);
    task->wake_tick = now + ticks;
    if (task->wake_tick == 0)
        task->wake_tick = 1;
    switch_status = task_switch_to_ready(TASK_BLOCKED);
    if (switch_status == 0)
        task->wake_tick = 0; /* A pending wake cancelled the sleep. */
    task_irq_restore(irq_flags);
    return switch_status < 0 ? -1 : 0;
}

int task_wake_task(uint32_t task_id)
{
    struct task *task;
    uintptr_t irq_flags = task_lock_acquire();
    if (!scheduler_started || task_id >= TASK_COUNT) {
        task_lock_release(irq_flags);
        return -1;
    }
    task = &tasks[task_id];
    if (task->state != TASK_BLOCKED) {
        task_lock_release(irq_flags);
        return -1;
    }
    if (task->process_id != 0 &&
        qm_process_runtime_wake(task->process_id) != QM_OK) {
        task_lock_release(irq_flags);
        return -1;
    }
    task_ready_wake_locked(task);
    task_lock_release(irq_flags);
    return 0;
}

int task_wake_task_pending(uint32_t task_id)
{
    struct task *task;
    uintptr_t irq_flags = task_lock_acquire();
    if (!scheduler_started || task_id >= TASK_COUNT) {
        task_lock_release(irq_flags);
        return -1;
    }
    task = &tasks[task_id];
    if (task->state == TASK_BLOCKED) {
        if (task->process_id != 0 &&
            qm_process_runtime_wake(task->process_id) != QM_OK) {
            task_lock_release(irq_flags);
            return -1;
        }
        task->wake_pending = 0U;
        task_ready_wake_locked(task);
        task_lock_release(irq_flags);
        return 0;
    }
    if (task->state == TASK_READY || task->state == TASK_RUNNING) {
        task->wake_pending = 1U;
        task_lock_release(irq_flags);
        return 0;
    }
    task_lock_release(irq_flags);
    return -1;
}

int task_wake_process(uint64_t process_id)
{
    uint32_t i;
    if (process_id == 0)
        return -1;
    for (i = TASK_USER_FIRST_ID; i < TASK_COUNT; ++i) {
        if (tasks[i].process_id == process_id)
            return task_wake_task(i);
    }
    return -1;
}

static void task_preempt_timer_tick_internal(int interrupted_from_cpl3)
{
    int switch_status;
    if (!scheduler_started)
        return;
    if (__atomic_load_n(&scheduler_ticks, __ATOMIC_ACQUIRE) != UINT64_MAX)
        (void)__atomic_add_fetch(&scheduler_ticks, 1U, __ATOMIC_ACQ_REL);
    (void)qm_sched_cpu_note_tick(task_local_cpu_id(), 0);
    task_wake_expired();
    if (task_current_local() == 0 ||
        task_current_local()->state != TASK_RUNNING)
        return;
    {
        uint32_t *quantum = task_quantum_slot();
        ++(*quantum);
        if (!qm_sched_round_robin_quantum_expired(
                *quantum, TASK_PREEMPT_QUANTUM_TICKS))
            return;
    }

    switch_status = task_switch_to_ready(TASK_READY);
    /* This line resumes on the task whose CPL3 interrupt was preempted. */
    if (interrupted_from_cpl3 && switch_status > 0) {
        uint64_t count = __atomic_add_fetch(
            &cpl3_preemption_count, 1U, __ATOMIC_ACQ_REL);
        if (count == 1U)
            serial_puts("[Ring 3] PIT preemption from CPL3 with dedicated RSP0 stack: PASS.\n");
    }
}

/*
 * Cross-core reschedule entry: a remote CPU woke a task owned by this CPU.
 * Switch immediately when a runnable task is waiting.
 */
void task_reschedule_point(void)
{
    uintptr_t irq_flags = task_irq_save();
    uint32_t cpu_id = task_local_cpu_id();
    /*
     * Only this CPU's own dispatch pointer is trusted here.  An AP that has not
     * entered its scheduler loop yet has no current task and must not borrow the
     * boot CPU's context; an IPI arriving then is a no-op, and the pending flag
     * makes the next dispatch step observe the newly queued task.
     */
    struct task *task = (struct task *)qm_sched_cpu_current_task(cpu_id);

    if (scheduler_started && qm_sched_cpu_is_started(cpu_id) && task != 0 &&
        task->state == TASK_RUNNING &&
        task_find_ready(cpu_id, cpu_index[cpu_id]) >= 0)
        (void)task_switch_to_ready(TASK_READY);
    task_irq_restore(irq_flags);
}

void task_preempt_timer_tick(void)
{
    task_preempt_timer_tick_internal(0);
}

void task_preempt_timer_tick_from_cpl3(void)
{
    task_preempt_timer_tick_internal(1);
}

uint64_t task_cpl3_preemption_count(void)
{
    return __atomic_load_n(&cpl3_preemption_count, __ATOMIC_ACQUIRE);
}

int task_scheduler_is_started(void)
{
    return scheduler_started;
}

/* Global timer-tick counter, read by the SMP stress reporter for pacing. */
uint64_t task_scheduler_ticks(void)
{
    return __atomic_load_n(&scheduler_ticks, __ATOMIC_ACQUIRE);
}

int task_create_kernel_thread(void (*entry)(void *), void *argument,
                              uint32_t priority, uint64_t group_id,
                              uint64_t thread_handle, uint32_t *out_task_id)
{
    uintptr_t irq_flags;
    unsigned int i;

    if (entry == 0 || group_id == 0 || thread_handle == 0 ||
        out_task_id == 0 || priority > 255U)
        return -1;
    irq_flags = task_lock_acquire();
    if (!scheduler_started) {
        task_lock_release(irq_flags);
        return -1;
    }
    for (i = TASK_DYNAMIC_FIRST_ID; i < TASK_COUNT; ++i) {
        struct task *task = &tasks[i];
        if (task->state != TASK_UNUSED && task->state != TASK_DEAD)
            continue;
        task_init_one(task, i, task_dynamic_kernel_entry, TASK_READY);
        task->kernel_entry = entry;
        task->kernel_argument = argument;
        task->kernel_group_id = group_id;
        task->thread_handle = thread_handle;
        task->priority = priority;
        task->home_cpu = task_ready_cpu_id();
        ((struct context *)task->ctx)->r13 = (uint64_t)(uintptr_t)argument;
        *out_task_id = i;
        (void)task_ready_enqueue_locked(task);
        task_lock_release(irq_flags);
        return 0;
    }
    task_lock_release(irq_flags);
    return -1;
}

void task_start(void) __attribute__((noreturn));
void task_start(void)
{
    struct context *bootstrap_context = 0;
    struct task *boot_task = task_current_local();
    if (boot_task == 0 ||
        task_activate_address_space(boot_task) != VM_OK) {
        serial_puts("Scheduler: initial runtime/address-space activation failed.\n");
        task_halt();
    }
    boot_task->state = TASK_RUNNING;
    task_activate_kernel_stack(boot_task);
    switch_to(&bootstrap_context, boot_task->ctx);
    task_halt();
}

void task_exit(void)
{
    struct task *old;
    qm_process_info_t process_info;
    uintptr_t irq_flags;

    /*
     * A returning task must not be preempted or migrated halfway through
     * teardown.  The lock is dropped before the switch because the switch
     * helper takes it again and this spinlock is not recursive.
     */
    irq_flags = task_lock_acquire();
    old = task_current_local();
    if (old == 0 || old == &idle_tasks[task_local_cpu_id()])
        task_halt();

    if (old->process_id != 0) {
        if (qm_process_query(old->process_id, &process_info) == QM_OK &&
            process_info.state != QM_PROCESS_EXITED) {
            if (qm_process_runtime_terminate(old->process_id, -1) != QM_OK) {
                serial_puts("Scheduler: failed to terminate exited user task.\n");
                task_halt();
            }
        }
        if (qm_process_runtime_reap(old->process_id) != QM_OK) {
            serial_puts("Scheduler: failed to reap user process resources.\n");
            task_halt();
        }
        serial_puts("[Ring 3] ELF process exit and page reclamation: PASS.\n");
    }

    old->wake_tick = 0;
    task_lock_release(irq_flags);
    /* The DEAD transition is published by the switch helper under the lock. */
    if (task_switch_to_ready(TASK_DEAD) <= 0)
        task_halt();
    task_halt();
}

uint32_t task_home_cpu(uint32_t task_id)
{
    if (task_id >= TASK_COUNT)
        return QM_SCHED_MAX_CPUS;
    return tasks[task_id].home_cpu;
}

int task_is_queued(uint32_t task_id)
{
    if (task_id >= TASK_COUNT)
        return -1;
    return tasks[task_id].queued != 0U ? 1 : 0;
}

int task_resched_cpu(uint32_t cpu_id)
{
    return qm_sched_cpu_resched(cpu_id) == QM_OK ? 0 : -1;
}

uint32_t task_cpu_runnable(uint32_t cpu_id)
{
    return qm_sched_cpu_runnable(cpu_id);
}

void task_set_ipi_transport(qm_sched_ipi_fn send, void *context)
{
    qm_sched_cpu_set_ipi_transport(send, context);
}

/*
 * APs run the scheduler only when the build enables it.  The default build
 * keeps APs parked in their idle loop so the validated single-core boot path
 * is unchanged.
 */
int task_smp_scheduler_enabled(void)
{
#if defined(QMjy_SMP_SCHED_ENABLED) && (QMjy_SMP_SCHED_ENABLED != 0)
    return 1;
#else
    return 0;
#endif
}

/*
 * Moves a task between CPUs.  Only runnable or blocked tasks may migrate: the
 * running task is always the one executing this call.
 */
int task_migrate(uint32_t task_id, uint32_t cpu_id)
{
    struct task *task;
    uintptr_t irq_flags;
    uint32_t previous_cpu;

    if (task_id >= TASK_COUNT || cpu_id >= QM_SCHED_MAX_CPUS)
        return -1;
    if (!qm_sched_cpu_is_online(cpu_id))
        return -1;

    irq_flags = task_lock_acquire();
    task = &tasks[task_id];
    /*
     * A RUNNING task is being dispatched right now: its CPU may already have
     * published it as current.  Refusing here is what keeps migration and
     * dispatch from racing on the same task.
     */
    if (task->state != TASK_READY && task->state != TASK_BLOCKED) {
        task_lock_release(irq_flags);
        return -1;
    }
    /* Process tasks stay on the boot CPU: see task_configure_user_process(). */
    if (task->process_id != 0 && cpu_id != 0U) {
        task_lock_release(irq_flags);
        return -1;
    }
    if (task->home_cpu == cpu_id) {
        task_lock_release(irq_flags);
        return 0;
    }
    previous_cpu = task->home_cpu;
    if (task->state == TASK_READY) {
        (void)qm_sched_cpu_remove(previous_cpu, (void *)task);
        task->queued = 0U;
    }
    task->home_cpu = cpu_id;
    if (task->state == TASK_READY) {
        if (task_ready_enqueue_locked(task) != QM_OK) {
            /* Roll back so the task is never stranded off every run queue. */
            task->home_cpu = previous_cpu;
            (void)task_ready_enqueue_locked(task);
            task_lock_release(irq_flags);
            return -1;
        }
        (void)qm_sched_cpu_note_migration(cpu_id);
        (void)qm_sched_cpu_resched(cpu_id);
    }
    task_lock_release(irq_flags);
    return 0;
}

int task_set_home_cpu(uint32_t task_id, uint32_t cpu_id)
{
    return task_migrate(task_id, cpu_id);
}

/*
 * One AP dispatch step: take exactly one task off this CPU's run queue and run
 * it until it blocks, exits or is preempted away.  Split out of the loop so a
 * host test can drive it from a worker thread impersonating an AP.
 */
int task_ap_dispatch_once(uint32_t cpu_id)
{
    struct task *idle;
    struct task *next = NULL;
    uintptr_t irq_flags;

    if (cpu_id == 0U || cpu_id >= QM_SCHED_MAX_CPUS)
        return -1;
    idle = &idle_tasks[cpu_id];

    irq_flags = task_lock_acquire();
    if (task_ready_dequeue_locked(cpu_id, &next) != QM_OK || next == NULL) {
        task_lock_release(irq_flags);
        return 0;
    }
    if (next->state != TASK_READY) {
        /* Someone else already owns this task's state (blocked or running). */
        QM_SMP_STRESS_HOOK(qm_smp_stress_note_bad_dequeue);
        task_lock_release(irq_flags);
        return 0;
    }
    if (next->home_cpu != cpu_id) {
        /* Migrated away while the stale queue entry was still in flight. */
        QM_SMP_STRESS_HOOK(qm_smp_stress_note_stale_home);
        (void)task_ready_enqueue_locked(next);
        task_lock_release(irq_flags);
        return 0;
    }
    if (next->process_id != 0) {
        /*
         * User processes are pinned to the boot CPU (see
         * task_configure_user_process): the process runtime keeps one
         * machine-wide current record and an AP has no way to retire it.  A
         * user task on an AP queue is a scheduler bug, so hand it back to its
         * home queue instead of running CPL3 code on a CPU whose runtime state
         * nobody maintains.
         */
        QM_SMP_STRESS_HOOK(qm_smp_stress_note_bad_dequeue);
        (void)task_ready_enqueue_locked(next);
        task_lock_release(irq_flags);
        return 0;
    }
    next->state = TASK_RUNNING;
    (void)qm_sched_cpu_set_current(cpu_id, (void *)next);
    task_lock_release(irq_flags);

    if (task_activate_address_space(next) != VM_OK) {
        irq_flags = task_lock_acquire();
        next->state = TASK_DEAD;
        task_lock_release(irq_flags);
        (void)qm_sched_cpu_set_current(cpu_id, (void *)idle);
        return -1;
    }
    task_activate_kernel_stack(next);
    (void)qm_sched_cpu_note_switch(cpu_id);
    idle->state = TASK_RUNNING;
    switch_to(&idle->ctx, next->ctx);
    /* Resumes here after the task blocks, exits or is preempted away. */
    (void)qm_sched_cpu_set_current(cpu_id, (void *)idle);
    return 1;
}

/*
 * AP scheduler entry.  Called by an application processor once its per-CPU
 * descriptor tables, LAPIC and CPU-local record are online.  The AP runs its
 * own idle context and only ever switches to tasks queued on its own run
 * queue.
 */
int task_start_ap_scheduler(uint32_t cpu_id)
{
    struct task *idle;

    if (!task_smp_scheduler_enabled() || cpu_id == 0U ||
        cpu_id >= QM_SCHED_MAX_CPUS || !scheduler_started)
        return -1;
    if (!qm_sched_cpu_is_online(cpu_id))
        return -1;

    idle = &idle_tasks[cpu_id];
    idle->state = TASK_RUNNING;
    (void)qm_sched_cpu_set_current(cpu_id, (void *)idle);
    (void)qm_sched_cpu_set_started(cpu_id);
    serial_line_begin();
    serial_puts("[SMP-SCHED] AP scheduler running on cpu=");
    task_serial_hex32(cpu_id);
    serial_puts("\n");
    serial_line_end();

    for (;;) {
        if (task_ap_dispatch_once(cpu_id) == 0) {
#ifndef VM_HOST_TEST
            __asm__ volatile("sti; hlt" ::: "memory");
#endif
        }
    }
}

static void task_serial_hex32(uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    char buffer[11];
    uint32_t i;

    buffer[0] = '0';
    buffer[1] = 'x';
    for (i = 0U; i < 8U; ++i)
        buffer[2U + i] = digits[(value >> (28U - 4U * i)) & 0xFU];
    buffer[10] = '\0';
    serial_puts(buffer);
}

static void task_smp_demo_entry(void *argument)
{
    uint32_t cpu = task_local_cpu_id();
    uint32_t tag = (uint32_t)(uintptr_t)argument;
    uint64_t last_print = 0U;

    if (cpu >= QM_SCHED_MAX_CPUS)
        task_halt();
    (void)__atomic_add_fetch(&g_smp_demo_runs[cpu], 1U, __ATOMIC_ACQ_REL);
    serial_line_begin();
    serial_puts("[SMP-SCHED] task tag=");
    task_serial_hex32(tag);
    serial_puts(" executed on cpu=");
    task_serial_hex32(cpu);
    serial_puts("\n");
    serial_line_end();
    for (;;) {
        uint64_t now = task_scheduler_ticks();

        /*
         * One heartbeat line per second per CPU.  Printing on every yield made a
         * single QEMU run emit over a million lines, which buried the evidence
         * and made a long stress run fill the disk without adding information:
         * the line still proves that this CPU is running this task.
         */
        if (now - last_print >= 100U) {
            last_print = now;
            serial_line_begin();
            serial_puts("[SMP-SCHED] heartbeat cpu=");
            task_serial_hex32(task_local_cpu_id());
            serial_puts("\n");
            serial_line_end();
        }
        task_yield();
    }
}

void task_smp_scheduler_arm(void)
{
    __atomic_store_n(&g_ap_sched_ready, 1U, __ATOMIC_RELEASE);
#if defined(QM_SMP_STRESS)
    /*
     * Stage 3 stress harness.  It is started here, next to the arming of AP
     * scheduling, so the workers exist before any AP can dispatch, and it is
     * only linked into SMP_STRESS=1 kernels.
     */
    if (task_smp_stress_start() != 0)
        serial_puts("[SMP-STRESS] WARNING: stress harness did not start.\n");
#endif
}

int task_smp_scheduler_ready(void)
{
    return __atomic_load_n(&g_ap_sched_ready, __ATOMIC_ACQUIRE) != 0U;
}

int task_smp_selftest_start(uint32_t tasks_per_ap)
{
    uint32_t cpu;
    uint32_t n;
    uint32_t ap_count = 0U;
    uint32_t queued = 0U;

    if (!task_smp_scheduler_enabled() || tasks_per_ap == 0U)
        return -1;
    if (!scheduler_started)
        return -1;
    for (cpu = 1U; cpu < QM_SCHED_MAX_CPUS; ++cpu) {
        if (!qm_sched_cpu_is_online(cpu))
            continue;
        ++ap_count;
        for (n = 0U; n < tasks_per_ap; ++n) {
            uint32_t task_id = TASK_INVALID_ID;
            uint64_t handle = ((uint64_t)cpu << 32) | (uint64_t)(n + 1U);
            uint32_t tag = (cpu << 8) | (n + 1U);

            if (task_create_kernel_thread(task_smp_demo_entry,
                                          (void *)(uintptr_t)tag,
                                          0U, 1U, handle, &task_id) != 0)
                return -1;
            if (task_migrate(task_id, cpu) != 0)
                return -1;
            serial_line_begin();
            serial_puts("[SMP-SCHED] queued task ");
            task_serial_hex32(task_id);
            serial_puts(" on cpu=");
            task_serial_hex32(cpu);
            serial_puts("\n");
            serial_line_end();
            ++queued;
        }
    }
    if (ap_count == 0U || queued == 0U) {
        /* Never report a self-test that queued nothing: no AP is schedulable. */
        serial_puts("[SMP-SCHED] no application processor is online to the scheduler.\n");
        return -1;
    }
    serial_line_begin();
    serial_puts("[SMP-SCHED] queued ");
    task_serial_hex32(queued);
    serial_puts(" self-test tasks across ");
    task_serial_hex32(ap_count);
    serial_puts(" APs.\n");
    serial_line_end();
    return 0;
}

uint64_t task_smp_demo_runs(uint32_t cpu_id)
{
    if (cpu_id >= QM_SCHED_MAX_CPUS)
        return 0U;
    return __atomic_load_n(&g_smp_demo_runs[cpu_id], __ATOMIC_ACQUIRE);
}
