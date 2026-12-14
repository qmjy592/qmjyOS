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

extern void switch_to(struct context **old_ctx, struct context *new_ctx);
extern void task_trampoline(void);
extern void ring3_enter(uint64_t user_rsp, uint64_t user_rip);
extern uint64_t *ring3_saved_kernel_rsp_ptr;
extern void qm_x86_64_tss_set_rsp0(uint64_t rsp0)
    __attribute__((weak));

static __attribute__((noreturn)) void task_halt(void);

static struct task tasks[TASK_COUNT];
static struct task idle_task;
struct task *current_task = 0;
static unsigned int current_index = 0;
static uint32_t task_quantum_elapsed = 0;
static uint64_t scheduler_ticks = 0;
static volatile uint64_t cpl3_preemption_count = 0;
static int scheduler_started = 0;
static qm_sched_run_queue_t g_per_cpu_ready_queues[QM_SMP_MAX_CPUS];

/*
 * Scheduler state is shared with the PIT interrupt handler.  On the current
 * single-CPU runtime, disabling local interrupts makes task-table updates and
 * voluntary context switches atomic with respect to timer preemption.  This
 * is deliberately not presented as an SMP lock; AP startup remains disabled.
 */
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

static uint32_t task_ready_cpu_id(void)
{
#if defined(VM_HOST_TEST)
    return 0U;
#else
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_current();
    if (cpu == NULL)
        return 0U;
    return cpu->logical_id;
#endif
}

static qm_status_t task_ready_enqueue(struct task *task)
{
    uint32_t cpu_id = task_ready_cpu_id();
    if (task == NULL || cpu_id >= QM_SMP_MAX_CPUS)
        return QM_ERR_INVALID;
    return qm_sched_run_queue_enqueue(&g_per_cpu_ready_queues[cpu_id],
                                      (void *)task);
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
    return current_task != 0 ? current_task->process_id : 0;
}

uint32_t task_current_id(void)
{
    return current_task != 0 ? current_task->id : TASK_INVALID_ID;
}

task_state_t task_get_state(uint32_t task_id)
{
    if (task_id >= TASK_COUNT)
        return TASK_UNUSED;
    return tasks[task_id].state;
}

static void task_a(void)
{
    uint64_t n = 0;
    for (;;) {
        if (++n % 100000U == 0)
            serial_puts("[task A] running\n");
    }
}

static void task_b(void)
{
    uint64_t n = 0;
    for (;;) {
        if (++n % 100000U == 0)
            serial_puts("[task B] running\n");
    }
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
    if (current_task == 0 || current_task->process_id == 0 ||
        current_task->user_stack_pointer == 0 ||
        current_task->user_entry == 0)
        task_exit();
    serial_puts("[Ring 3] Private CR3 activated. Entering CPL3.\n");
    ring3_enter(current_task->user_stack_pointer, current_task->user_entry);
    serial_puts("[Ring 3] Basic privilege transition: PASS.\n");
    task_exit();
}

static void task_dynamic_kernel_entry(void)
{
    struct task *task = current_task;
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

    runtime_status = qm_process_runtime_switch(0);
    if (runtime_status != QM_OK)
        return VM_ERR_CORRUPT;
    if (task->address_space == 0)
        return vm_activate();
    return vm_address_space_activate(task->address_space);
}

int task_set_address_space(uint32_t task_id,
                           vm_address_space_t *address_space)
{
    uintptr_t irq_flags = task_irq_save();
    if (task_id >= TASK_COUNT || tasks[task_id].process_id != 0 ||
        tasks[task_id].state == TASK_DEAD ||
        tasks[task_id].state == TASK_BLOCKED) {
        task_irq_restore(irq_flags);
        return -1;
    }
    tasks[task_id].address_space = address_space;
    task_irq_restore(irq_flags);
    return 0;
}

int task_configure_user_process(uint32_t task_id, uint64_t process_id,
                                uint64_t user_stack_pointer,
                                uint64_t user_entry)
{
    struct task *task;
    uint32_t i;
    uintptr_t irq_flags = task_irq_save();
    if (!scheduler_started || task_id < TASK_USER_FIRST_ID ||
        task_id >= TASK_COUNT || process_id == 0 ||
        user_stack_pointer == 0 || user_entry == 0) {
        task_irq_restore(irq_flags);
        return -1;
    }
    task = &tasks[task_id];
    if (task->state != TASK_UNUSED && task->state != TASK_DEAD) {
        task_irq_restore(irq_flags);
        return -1;
    }
    /* A process must have exactly one scheduler task owner. */
    for (i = TASK_USER_FIRST_ID; i < TASK_COUNT; ++i) {
        if (i != task_id && tasks[i].process_id == process_id &&
            tasks[i].state != TASK_UNUSED && tasks[i].state != TASK_DEAD) {
            task_irq_restore(irq_flags);
            return -1;
        }
    }

    task_init_one(task, task_id, task_user_process, TASK_READY);
    task->process_id = process_id;
    task->user_stack_pointer = user_stack_pointer;
    task->user_entry = user_entry;
    (void)task_ready_enqueue(task);
    task_irq_restore(irq_flags);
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

static int task_find_ready(unsigned int after_index)
{
    uint8_t states[TASK_COUNT];
    unsigned int i;

    for (i = 0; i < TASK_COUNT; ++i)
        states[i] = (uint8_t)tasks[i].state;

    return qm_sched_round_robin_select_ready(
        states, TASK_COUNT, after_index, (uint8_t)TASK_READY);
}

/* Called with interrupts disabled (from an interrupt gate or task state API). */
static int task_switch_to_ready(task_state_t old_state)
{
    struct task *old = current_task;
    struct task *next;
    int next_index;
    int old_is_idle;

    if (old == 0)
        return -1;
    old_is_idle = old == &idle_task;
    next_index = task_find_ready(current_index);

    if (next_index < 0) {
        if (old_is_idle) {
            task_quantum_elapsed = 0;
            old->state = TASK_RUNNING;
            return 0;
        }
        next = &idle_task;
        next_index = (int)TASK_COUNT;
    } else {
        next = &tasks[(unsigned int)next_index];
    }

    if (next == old) {
        old->state = TASK_RUNNING;
        task_quantum_elapsed = 0;
        return 0;
    }

    if (task_activate_address_space(next) != VM_OK) {
        serial_puts("Scheduler: address-space/runtime switch failed; halting.\n");
        return -1;
    }

    old->state = old_is_idle ? TASK_READY : old_state;
    if (old_state == TASK_READY && !old_is_idle)
        (void)task_ready_enqueue(old);
    next->state = TASK_RUNNING;
    if (next_index >= 0 &&
        (uint32_t)next_index < (uint32_t)TASK_COUNT) {
        (void)qm_sched_run_queue_remove(
            &g_per_cpu_ready_queues[task_ready_cpu_id()], next);
    }
    old->switches++;
    current_index = (unsigned int)next_index;
    current_task = next;
    task_activate_kernel_stack(next);
    task_quantum_elapsed = 0;
    switch_to(&old->ctx, next->ctx);
    return 1;
}

static void task_wake_expired(void)
{
    uint32_t i;
    for (i = 0; i < TASK_COUNT; ++i) {
        struct task *task = &tasks[i];
        if (task->state == TASK_BLOCKED && task->wake_tick != 0 &&
            (int64_t)(scheduler_ticks - task->wake_tick) >= 0) {
            if (task->process_id != 0 &&
                qm_process_runtime_wake(task->process_id) != QM_OK)
                continue;
            task->wake_tick = 0;
            task->state = TASK_READY;
            (void)task_ready_enqueue(task);
        }
    }
}

void task_init(void)
{
    unsigned int i;
    for (i = 0U; i < QM_SMP_MAX_CPUS; ++i)
        qm_sched_run_queue_init(&g_per_cpu_ready_queues[i]);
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
    }
    task_init_one(&tasks[0], 0, task_a, TASK_READY);
    task_init_one(&tasks[1], 1, task_b, TASK_READY);
    task_init_one(&idle_task, TASK_INVALID_ID, task_idle, TASK_READY);
    (void)task_ready_enqueue(&tasks[1]);
    current_index = 0;
    current_task = &tasks[0];
    current_task->state = TASK_RUNNING;
    task_quantum_elapsed = 0;
    scheduler_ticks = 0;
    __atomic_store_n(&cpl3_preemption_count, 0U, __ATOMIC_RELEASE);
    scheduler_started = 1;
    task_activate_kernel_stack(current_task);
    serial_puts("Scheduler initialized (2 kernel tasks, 8 user task slots, idle context).\n");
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
    if (current_task == 0 || current_task->state != TASK_RUNNING) {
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

    task = current_task;
    if (!scheduler_started || task == 0 || task == &idle_task ||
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
    task->state = TASK_BLOCKED;
    switch_status = task_switch_to_ready(TASK_BLOCKED);
    task_irq_restore(irq_flags);
    return switch_status < 0 ? -1 : 0;
}

int task_sleep_current(uint64_t ticks)
{
    struct task *task;
    uintptr_t irq_flags;
    int switch_status;

    if (ticks == 0) {
        task_yield();
        return 0;
    }
    irq_flags = task_irq_save();
    task = current_task;
    if (!scheduler_started || task == 0 || task == &idle_task ||
        task->state != TASK_RUNNING || UINT64_MAX - scheduler_ticks < ticks) {
        task_irq_restore(irq_flags);
        return -1;
    }
    if (task->process_id != 0 &&
        qm_process_runtime_block_current() != QM_OK) {
        task_irq_restore(irq_flags);
        return -1;
    }
    task->wake_tick = scheduler_ticks + ticks;
    if (task->wake_tick == 0)
        task->wake_tick = 1;
    task->state = TASK_BLOCKED;
    switch_status = task_switch_to_ready(TASK_BLOCKED);
    task_irq_restore(irq_flags);
    return switch_status < 0 ? -1 : 0;
}

int task_wake_task(uint32_t task_id)
{
    struct task *task;
    uintptr_t irq_flags = task_irq_save();
    if (!scheduler_started || task_id >= TASK_COUNT) {
        task_irq_restore(irq_flags);
        return -1;
    }
    task = &tasks[task_id];
    if (task->state != TASK_BLOCKED) {
        task_irq_restore(irq_flags);
        return -1;
    }
    if (task->process_id != 0 &&
        qm_process_runtime_wake(task->process_id) != QM_OK) {
        task_irq_restore(irq_flags);
        return -1;
    }
    task->wake_tick = 0;
    task->state = TASK_READY;
    (void)task_ready_enqueue(task);
    task_irq_restore(irq_flags);
    return 0;
}

int task_wake_task_pending(uint32_t task_id)
{
    struct task *task;
    uintptr_t irq_flags = task_irq_save();
    if (!scheduler_started || task_id >= TASK_COUNT) {
        task_irq_restore(irq_flags);
        return -1;
    }
    task = &tasks[task_id];
    if (task->state == TASK_BLOCKED) {
        if (task->process_id != 0 &&
            qm_process_runtime_wake(task->process_id) != QM_OK) {
            task_irq_restore(irq_flags);
            return -1;
        }
        task->wake_tick = 0U;
        task->wake_pending = 0U;
        task->state = TASK_READY;
        (void)task_ready_enqueue(task);
        task_irq_restore(irq_flags);
        return 0;
    }
    if (task->state == TASK_READY || task->state == TASK_RUNNING) {
        task->wake_pending = 1U;
        task_irq_restore(irq_flags);
        return 0;
    }
    task_irq_restore(irq_flags);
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
    if (scheduler_ticks != UINT64_MAX)
        ++scheduler_ticks;
    task_wake_expired();
    if (current_task == 0 || current_task->state != TASK_RUNNING)
        return;
    ++task_quantum_elapsed;
    if (!qm_sched_round_robin_quantum_expired(
            task_quantum_elapsed, TASK_PREEMPT_QUANTUM_TICKS))
        return;

    switch_status = task_switch_to_ready(TASK_READY);
    /* This line resumes on the task whose CPL3 interrupt was preempted. */
    if (interrupted_from_cpl3 && switch_status > 0) {
        uint64_t count = __atomic_add_fetch(
            &cpl3_preemption_count, 1U, __ATOMIC_ACQ_REL);
        if (count == 1U)
            serial_puts("[Ring 3] PIT preemption from CPL3 with dedicated RSP0 stack: PASS.\n");
    }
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

int task_create_kernel_thread(void (*entry)(void *), void *argument,
                              uint32_t priority, uint64_t group_id,
                              uint64_t thread_handle, uint32_t *out_task_id)
{
    uintptr_t irq_flags;
    unsigned int i;

    if (entry == 0 || group_id == 0 || thread_handle == 0 ||
        out_task_id == 0 || priority > 255U)
        return -1;
    irq_flags = task_irq_save();
    if (!scheduler_started) {
        task_irq_restore(irq_flags);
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
        ((struct context *)task->ctx)->r13 = (uint64_t)(uintptr_t)argument;
        *out_task_id = i;
        (void)task_ready_enqueue(task);
        task_irq_restore(irq_flags);
        return 0;
    }
    task_irq_restore(irq_flags);
    return -1;
}

void task_start(void) __attribute__((noreturn));
void task_start(void)
{
    struct context *bootstrap_context = 0;
    if (current_task == 0 ||
        task_activate_address_space(current_task) != VM_OK) {
        serial_puts("Scheduler: initial runtime/address-space activation failed.\n");
        task_halt();
    }
    current_task->state = TASK_RUNNING;
    task_activate_kernel_stack(current_task);
    switch_to(&bootstrap_context, current_task->ctx);
    task_halt();
}

void task_exit(void)
{
    struct task *old;
    qm_process_info_t process_info;

    /* A returning task must not be preempted halfway through teardown. */
    (void)task_irq_save();
    old = current_task;
    if (old == 0 || old == &idle_task)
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

    old->state = TASK_DEAD;
    old->wake_tick = 0;
    if (task_switch_to_ready(TASK_DEAD) <= 0)
        task_halt();
    task_halt();
}
