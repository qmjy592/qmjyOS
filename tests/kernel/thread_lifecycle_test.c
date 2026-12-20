#include "qmjy/task.h"
#include "thread_manager.h"
#include "task.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static task_state_t scheduler_states[TASK_COUNT];
static uint8_t scheduler_wake_pending[TASK_COUNT];
static uint32_t next_task_id = TASK_DYNAMIC_FIRST_ID;
static uint32_t current_task_id = 0;
static int scheduler_started = 1;
static uint32_t complete_on_block_task = TASK_INVALID_ID;
static qm_thread_id_t completing_thread_handle;
static int competing_join_exit_code;

int task_scheduler_is_started(void)
{
    return scheduler_started;
}

int task_create_kernel_thread(void (*entry)(void *), void *argument,
                              uint32_t priority, uint64_t group_id,
                              uint64_t thread_handle, uint32_t *out_task_id)
{
    (void)entry;
    (void)argument;
    (void)priority;
    (void)group_id;
    (void)thread_handle;
    if (out_task_id == NULL || next_task_id >= TASK_COUNT)
        return -1;
    *out_task_id = next_task_id++;
    scheduler_states[*out_task_id] = TASK_READY;
    return 0;
}

task_state_t task_get_state(uint32_t task_id)
{
    if (task_id >= TASK_COUNT)
        return TASK_UNUSED;
    return scheduler_states[task_id];
}

uint32_t task_current_id(void)
{
    return current_task_id;
}

int task_block_current(void)
{
    if (current_task_id >= TASK_COUNT ||
        scheduler_states[current_task_id] != TASK_RUNNING)
        return -1;
    if (scheduler_wake_pending[current_task_id]) {
        scheduler_wake_pending[current_task_id] = 0U;
        return 0;
    }
    scheduler_states[current_task_id] = TASK_BLOCKED;
    if (complete_on_block_task != TASK_INVALID_ID) {
        uint32_t target = complete_on_block_task;
        complete_on_block_task = TASK_INVALID_ID;
        assert(qm_thread_complete_task(target, -37) == QM_OK);
        assert(qm_thread_try_join(completing_thread_handle,
                                  &competing_join_exit_code) == QM_ERR_BUSY);
        scheduler_states[target] = TASK_DEAD;
        scheduler_states[current_task_id] = TASK_RUNNING;
    }
    return 0;
}

int task_wake_task(uint32_t task_id)
{
    if (task_id >= TASK_COUNT || scheduler_states[task_id] != TASK_BLOCKED)
        return -1;
    scheduler_states[task_id] = TASK_READY;
    return 0;
}

int task_wake_task_pending(uint32_t task_id)
{
    if (task_id >= TASK_COUNT)
        return -1;
    if (scheduler_states[task_id] == TASK_BLOCKED) {
        scheduler_states[task_id] = TASK_READY;
        return 0;
    }
    if (scheduler_states[task_id] == TASK_READY ||
        scheduler_states[task_id] == TASK_RUNNING) {
        scheduler_wake_pending[task_id] = 1U;
        return 0;
    }
    return -1;
}

void task_yield(void) { }

void task_exit(void)
{
    assert(!"task_exit must not be called by this host test");
}

static void dummy_thread(void *argument)
{
    (void)argument;
}

int main(void)
{
    qm_process_id_t process;
    qm_process_id_t duplicate;
    qm_thread_id_t thread;
    qm_task_info_t info;
    int exit_code = 0;
    uint32_t scheduler_task;

    assert(qm_scheduler_is_started() == QM_TRUE);
    assert(qm_process_create("service-manager", &process) == QM_OK);
    assert(qm_process_create("service-manager", &duplicate) == QM_ERR_EXISTS);
    assert(qm_process_create("", &duplicate) == QM_ERR_INVALID);
    assert(qm_process_destroy(process) == QM_OK);

    assert(qm_process_create("service-manager", &process) == QM_OK);
    assert(qm_thread_create(process, dummy_thread, NULL, 7U, &thread) == QM_OK);
    assert(qm_process_destroy(process) == QM_ERR_BUSY);
    assert(qm_task_query(thread, &info) == QM_OK);
    assert(info.id == thread && info.state == QM_TASK_READY && info.priority == 7U);

    scheduler_task = next_task_id - 1U;
    current_task_id = scheduler_task;
    scheduler_states[scheduler_task] = TASK_RUNNING;
    assert(qm_scheduler_block(thread) == QM_OK);
    assert(qm_task_query(thread, &info) == QM_OK);
    assert(info.state == QM_TASK_BLOCKED);
    assert(qm_scheduler_wake(thread) == QM_OK);
    assert(qm_task_query(thread, &info) == QM_OK);
    assert(info.state == QM_TASK_READY);

    /* Join blocks the caller and the target exit wakes it before reaping. */
    current_task_id = 1U;
    scheduler_states[current_task_id] = TASK_RUNNING;
    complete_on_block_task = scheduler_task;
    completing_thread_handle = thread;
    assert(qm_thread_try_join(thread, &exit_code) == QM_ERR_BUSY);
    assert(qm_thread_join(thread, &exit_code) == QM_OK);
    assert(exit_code == -37);
    assert(qm_thread_join(thread, &exit_code) == QM_ERR_NOT_FOUND);
    assert(qm_process_destroy(process) == QM_OK);

    /* A wake delivered just before the task actually blocks must not be lost. */
    assert(qm_process_create("wake-race", &process) == QM_OK);
    assert(qm_thread_create(process, dummy_thread, NULL, 3U, &thread) == QM_OK);
    scheduler_task = next_task_id - 1U;
    assert(scheduler_states[scheduler_task] == TASK_READY);
    assert(qm_scheduler_wake(thread) == QM_OK);
    assert(scheduler_wake_pending[scheduler_task] == 1U);
    current_task_id = scheduler_task;
    scheduler_states[scheduler_task] = TASK_RUNNING;
    assert(qm_scheduler_block(thread) == QM_OK);
    assert(scheduler_states[scheduler_task] == TASK_RUNNING);
    assert(scheduler_wake_pending[scheduler_task] == 0U);
    assert(qm_thread_complete_task(scheduler_task, 9) == QM_OK);
    scheduler_states[scheduler_task] = TASK_DEAD;
    assert(qm_thread_try_join(thread, &exit_code) == QM_OK);
    assert(exit_code == 9);
    assert(qm_process_destroy(process) == QM_OK);

    scheduler_started = 0;
    assert(qm_scheduler_is_started() == QM_FALSE);
    assert(qm_process_create("early", &process) == QM_OK);
    assert(qm_thread_create(process, dummy_thread, NULL, 1U, &thread) == QM_ERR_STATE);
    assert(qm_process_destroy(process) == QM_OK);

    puts("Kernel process/thread create, block, wake, exit, join and reap: PASS");
    return 0;
}
