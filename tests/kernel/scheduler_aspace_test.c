#include "task.h"
#include "paging.h"
#include "qmjy/process.h"
#include "qmjy/process_runtime.h"
#include "qmjy/smp.h"
#include "qmjy/error.h"

#include <assert.h>
#include <stdio.h>

void serial_puts(const char *text)
{
    (void)text;
}

qm_status_t qm_thread_exit(int exit_code)
{
    (void)exit_code;
    return QM_ERR_STATE;
}

void task_trampoline(void)
{
}

void switch_to(struct context **old_context, struct context *new_context)
{
    if (old_context != NULL)
        *old_context = new_context;
}

static uint64_t observed_tss_rsp0;
uint64_t *ring3_saved_kernel_rsp_ptr;

qm_status_t qm_process_runtime_switch(uint64_t process_id)
{
    (void)process_id;
    return QM_OK;
}

/*
 * Host stub of the real transition: retiring the record means the CPU really
 * returns to the shared kernel root, so the mock must move the same state the
 * kernel moves (paging.c keeps a real active root here, it is not a no-op).
 */
qm_status_t qm_process_runtime_leave_kernel(void)
{
    return (qm_status_t)vm_activate();
}

qm_status_t qm_process_runtime_block_current(void)
{
    return QM_OK;
}

qm_status_t qm_process_runtime_wake(uint64_t process_id)
{
    return process_id != 0 ? QM_OK : QM_ERR_INVALID;
}

qm_status_t qm_process_runtime_query(uint64_t process_id,
                                     qm_process_runtime_info_t *out)
{
    if (process_id != 88U || out == NULL)
        return QM_ERR_NOT_FOUND;
    out->id = process_id;
    out->root_physical = 0x9000U;
    out->entry = 0x40002000U;
    out->user_stack_pointer = 0x7FFFF000U;
    out->owned_page_count = 3U;
    out->state = QM_PROCESS_READY;
    return QM_OK;
}

qm_status_t qm_process_runtime_terminate(uint64_t process_id, int32_t code)
{
    (void)process_id;
    (void)code;
    return QM_OK;
}

qm_status_t qm_process_runtime_reap(uint64_t process_id)
{
    (void)process_id;
    return QM_OK;
}

qm_status_t qm_process_query(uint64_t process_id, qm_process_info_t *out)
{
    (void)process_id;
    (void)out;
    return QM_ERR_NOT_FOUND;
}

void ring3_enter(uint64_t user_rsp, uint64_t user_rip)
{
    (void)user_rsp;
    (void)user_rip;
}

void qm_x86_64_tss_set_rsp0(uint64_t rsp0)
{
    observed_tss_rsp0 = rsp0;
}

qm_status_t qm_smp_cpu_local_set_current_task(void *task)
{
    (void)task;
    return QM_OK;
}

int main(void)
{
    vm_address_space_t first = {0};
    vm_address_space_t second = {0};

    assert(vm_init() == VM_OK);
    assert(vm_address_space_create(&first) == VM_OK);
    assert(vm_address_space_create(&second) == VM_OK);

    task_init();

    /* R2_TSS_STACK_ASSERTIONS */
    assert(task_kernel_stack_top(0) != 0);
    assert(task_kernel_stack_top(1) != 0);
    assert(task_kernel_stack_top(0) != task_kernel_stack_top(1));
    assert((task_kernel_stack_top(0) & 0xFULL) == 0);
    assert((task_kernel_stack_top(1) & 0xFULL) == 0);
    assert(task_kernel_stack_top(TASK_COUNT) == 0);
    assert(observed_tss_rsp0 == task_kernel_stack_top(0));
    assert(ring3_saved_kernel_rsp_ptr == &current_task->ring3_kernel_rsp);
    assert(task_kernel_stack_top(0) !=
           (uint64_t)(uintptr_t)(current_task->stack + sizeof(current_task->stack)));
    assert(task_set_address_space(0, &first) == 0);
    assert(task_set_address_space(1, &second) == 0);
    assert(task_set_address_space(TASK_COUNT, &first) != 0);

    /* task_yield must activate the next task's root before context switching. */
    task_yield();
    assert(current_task != NULL && current_task->id == 1U);
    assert(observed_tss_rsp0 == task_kernel_stack_top(1));
    assert(task_kernel_stack_top(1) !=
           (uint64_t)(uintptr_t)(current_task->stack + sizeof(current_task->stack)));
    assert(vm_current_root_physical() == second.root_physical);

    task_yield();
    assert(current_task != NULL && current_task->id == 0U);
    assert(observed_tss_rsp0 == task_kernel_stack_top(0));
    assert(vm_current_root_physical() == first.root_physical);

    /* A task without an explicit user root returns to the kernel address space. */
    assert(task_set_address_space(1, NULL) == 0);
    task_yield();
    assert(current_task != NULL && current_task->id == 1U);
    assert(observed_tss_rsp0 == task_kernel_stack_top(1));
    assert(task_kernel_stack_top(1) !=
           (uint64_t)(uintptr_t)(current_task->stack + sizeof(current_task->stack)));
    assert(vm_current_root_physical() == vm_root_physical());

    /* PIT timer ticks must switch fixed tasks without task-side yield calls. */
    assert(task_set_address_space(0, &first) == 0);
    assert(task_set_address_space(1, &second) == 0);
    for (uint32_t tick = 0; tick + 1U < TASK_PREEMPT_QUANTUM_TICKS; ++tick)
        task_preempt_timer_tick();
    assert(current_task != NULL && current_task->id == 1U);
    task_preempt_timer_tick();
    assert(current_task != NULL && current_task->id == 0U);
    assert(observed_tss_rsp0 == task_kernel_stack_top(0));
    assert(vm_current_root_physical() == first.root_physical);

    for (uint32_t tick = 0; tick + 1U < TASK_PREEMPT_QUANTUM_TICKS; ++tick)
        task_preempt_timer_tick();
    assert(current_task != NULL && current_task->id == 0U);
    task_preempt_timer_tick();
    assert(current_task != NULL && current_task->id == 1U);
    assert(observed_tss_rsp0 == task_kernel_stack_top(1));
    assert(task_kernel_stack_top(1) !=
           (uint64_t)(uintptr_t)(current_task->stack + sizeof(current_task->stack)));
    assert(vm_current_root_physical() == second.root_physical);

    /* Sleeping and explicit blocking must keep the scheduler making progress. */
    assert(task_sleep_current(3U) == 0);
    assert(current_task != NULL && current_task->id == 0U);
    assert(task_get_state(1U) == TASK_BLOCKED);
    for (uint32_t tick = 0; tick < 3U; ++tick)
        task_preempt_timer_tick();
    assert(task_get_state(1U) == TASK_READY);
    assert(current_task != NULL && current_task->id == 0U);
    for (uint32_t tick = 0; tick < 2U; ++tick)
        task_preempt_timer_tick();
    assert(current_task != NULL && current_task->id == 1U);

    assert(task_block_current() == 0);
    assert(current_task != NULL && current_task->id == 0U);
    assert(task_get_state(1U) == TASK_BLOCKED);
    assert(task_wake_task(1U) == 0);
    assert(task_get_state(1U) == TASK_READY);
    task_yield();
    assert(current_task != NULL && current_task->id == 1U);
    task_yield();
    assert(current_task != NULL && current_task->id == 0U);

    /*
     * Queue ownership invariant, repeated block/wake/switch interleaving:
     * a task is never queued while RUNNING and a wakeup is never lost.  This is
     * the loop the dup accounting used to trip over: a wake that arrived while
     * the task was still parking left a stale queue entry behind, and the next
     * yield enqueued the task a second time.
     */
    for (unsigned round = 0; round < 2000U; ++round) {
        assert(task_get_state(1U) == TASK_READY);
        assert(task_is_queued(1U) == 1);
        task_yield(); /* run task 1 */
        assert(current_task != NULL && current_task->id == 1U);
        assert(task_get_state(1U) == TASK_RUNNING);
        assert(task_is_queued(1U) == 0);
        assert(task_block_current() == 0);
        assert(task_get_state(1U) == TASK_BLOCKED);
        assert(task_is_queued(1U) == 0);
        assert(current_task != NULL && current_task->id == 0U);
        assert(task_wake_task(1U) == 0);
        assert(task_get_state(1U) == TASK_READY);
        assert(task_is_queued(1U) == 1);
    }
    /*
     * A wake that lands on a task which is still running only sets the pending
     * flag; it must not touch the run queue, and the task must stay dispatchable
     * exactly once when it does yield.
     */
    task_yield();
    assert(current_task != NULL && current_task->id == 1U);
    assert(task_is_queued(1U) == 0);
    assert(task_wake_task_pending(1U) == 0);
    assert(task_is_queued(1U) == 0);
    assert(task_get_state(1U) == TASK_RUNNING);
    task_yield();
    assert(current_task != NULL && current_task->id == 0U);
    assert(task_get_state(1U) == TASK_READY);
    assert(task_is_queued(1U) == 1);
    assert(task_wake_task(1U) != 0); /* already READY: no second queue entry */
    assert(task_is_queued(1U) == 1);
    /* Leave task 1 parked-blocked so the following cases keep their baseline. */

    /* Return to the kernel root before destroying either test address space. */
    assert(task_set_address_space(0, NULL) == 0);
    assert(task_set_address_space(1, NULL) == 0);
    task_yield();
    assert(current_task != NULL && current_task->id == 1U);
    assert(vm_current_root_physical() == vm_root_physical());
    task_yield();
    assert(current_task != NULL && current_task->id == 0U);
    assert(vm_current_root_physical() == vm_root_physical());

    /* A process-backed task joins the same round-robin scheduler. */
    assert(task_configure_user_process(2U, 77U, 0x7FFFFFF0ULL,
                                       0x40000000ULL) == 0);
    task_yield();
    assert(current_task != NULL && current_task->id == 1U);
    task_yield();
    assert(current_task != NULL && current_task->id == 2U);
    assert(current_task->process_id == 77U);
    assert(current_task->user_stack_pointer == 0x7FFFFFF0ULL);
    assert(current_task->user_entry == 0x40000000ULL);
    assert(ring3_saved_kernel_rsp_ptr == &current_task->ring3_kernel_rsp);
    assert(observed_tss_rsp0 == task_kernel_stack_top(2U));

    {
        uint32_t spawned_task = TASK_INVALID_ID;
        assert(task_spawn_user_process(88U, &spawned_task) == 0);
        assert(spawned_task == 3U);
        assert(task_get_state(spawned_task) == TASK_READY);
        {
            uint32_t duplicate_task = TASK_INVALID_ID;
            assert(task_spawn_user_process(88U, &duplicate_task) != 0);
            assert(duplicate_task == TASK_INVALID_ID);
            assert(task_configure_user_process(4U, 88U, 0x7FFFF000ULL,
                                               0x40003000ULL) != 0);
            assert(task_get_state(4U) == TASK_UNUSED);
        }
        assert(task_current_process_id() == 77U);
        task_yield();
        assert(current_task != NULL && current_task->id == 3U);
        assert(current_task->process_id == 88U);
        task_yield();
        assert(current_task != NULL && current_task->id == 0U);
    }

    /* The scheduler has returned to task zero with the kernel CR3 active. */
    assert(current_task != NULL && current_task->id == 0U);
    assert(vm_current_root_physical() == vm_root_physical());

    /* A timer interrupt classified as CPL3 must take the same preemptive path. */
    task_init();
    for (uint32_t tick = 0; tick + 1U < TASK_PREEMPT_QUANTUM_TICKS; ++tick)
        task_preempt_timer_tick_from_cpl3();
    assert(task_cpl3_preemption_count() == 0U);
    task_preempt_timer_tick_from_cpl3();
    assert(task_cpl3_preemption_count() == 1U);
    assert(current_task != NULL && current_task->id == 1U);

    assert(vm_address_space_destroy(&first) == VM_OK);
    assert(vm_address_space_destroy(&second) == VM_OK);
    assert(vm_tables_used() == 3U);

    puts("Scheduler process-slot, block/wake, CR3 and PIT-preemption tests: PASS");
    return 0;
}
