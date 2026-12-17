#ifndef TASK_H
#define TASK_H

#include <stdint.h>
#include "paging.h"
#include "sched_cpu.h"

#define TASK_KERNEL_DEMO_COUNT 2U
#define TASK_USER_PROCESS_SLOTS 8U
#define TASK_USER_FIRST_ID TASK_KERNEL_DEMO_COUNT
#define TASK_DYNAMIC_KERNEL_SLOTS 16U
#define TASK_DYNAMIC_FIRST_ID (TASK_KERNEL_DEMO_COUNT + TASK_USER_PROCESS_SLOTS)
#define TASK_COUNT (TASK_KERNEL_DEMO_COUNT + TASK_USER_PROCESS_SLOTS + TASK_DYNAMIC_KERNEL_SLOTS)
#define TASK_STACK_SIZE 4096U
#define TASK_PREEMPT_QUANTUM_TICKS 5U
#define TASK_INVALID_ID UINT32_MAX

typedef enum task_state {
    TASK_UNUSED = 0,
    TASK_READY,
    TASK_RUNNING,
    TASK_BLOCKED,
    TASK_DEAD
} task_state_t;

struct context {
    uint64_t r15, r14, r13, r12, rbx, rbp;
};

struct task {
    struct context *ctx;
    /* Ordinary Ring 0 execution/context-switch stack. */
    uint8_t stack[TASK_STACK_SIZE] __attribute__((aligned(16)));
    /* Dedicated TSS.RSP0 stack for CPL3 -> CPL0 interrupt/syscall entry. */
    uint8_t interrupt_stack[TASK_STACK_SIZE] __attribute__((aligned(16)));
    uint32_t id;
    task_state_t state;
    uint64_t switches;
    vm_address_space_t *address_space;
    uint64_t process_id;
    uint64_t user_stack_pointer;
    uint64_t user_entry;
    uint64_t ring3_kernel_rsp;
    uint64_t wake_tick;
    uint32_t wake_pending;
    void (*kernel_entry)(void *argument);
    void *kernel_argument;
    uint64_t kernel_group_id;
    uint64_t thread_handle;
    uint32_t priority;
    /* Logical CPU that owns this task and its ready-queue entry. */
    uint32_t home_cpu;
    /*
     * 1 while this task is present exactly once on its owner run queue.
     * Guarded by the task table lock, so a duplicate wake can never create a
     * second queue entry and a task can never run on two CPUs at once.
     */
    uint32_t queued;
};

void task_init(void);
int task_set_address_space(uint32_t task_id, vm_address_space_t *address_space);
int task_configure_user_process(uint32_t task_id, uint64_t process_id,
                                uint64_t user_stack_pointer,
                                uint64_t user_entry);
int task_spawn_user_process(uint64_t process_id, uint32_t *out_task_id);
uint64_t task_kernel_stack_top(uint32_t task_id);
uint64_t task_current_process_id(void);
uint32_t task_current_id(void);
task_state_t task_get_state(uint32_t task_id);
int task_block_current(void);
int task_sleep_current(uint64_t ticks);
int task_wake_task(uint32_t task_id);
int task_wake_task_pending(uint32_t task_id);
int task_wake_process(uint64_t process_id);
int task_create_kernel_thread(void (*entry)(void *), void *argument,
                              uint32_t priority, uint64_t group_id,
                              uint64_t thread_handle, uint32_t *out_task_id);
int task_set_home_cpu(uint32_t task_id, uint32_t cpu_id);
int task_migrate(uint32_t task_id, uint32_t cpu_id);
uint32_t task_home_cpu(uint32_t task_id);
/*
 * Diagnostics for host tests: 1 while the task sits on a run queue.  A task
 * that is RUNNING must never be queued, and a task that is queued must never
 * be seen twice; the stress build counts the second case as "dup".
 */
int task_is_queued(uint32_t task_id);
int task_resched_cpu(uint32_t cpu_id);
uint32_t task_cpu_runnable(uint32_t cpu_id);
void task_set_ipi_transport(qm_sched_ipi_fn send, void *context);
int task_smp_scheduler_enabled(void);
int task_start_ap_scheduler(uint32_t cpu_id);
/* BSP arms AP scheduling once the global scheduler and demo tasks are set. */
void task_smp_scheduler_arm(void);
int task_smp_scheduler_ready(void);
/* Queues one demo task per online AP and reports it over the serial line. */
int task_smp_selftest_start(uint32_t tasks_per_ap);
uint64_t task_smp_demo_runs(uint32_t cpu_id);
/* One AP dispatch step; the AP loop calls this, host tests drive it directly. */
int task_ap_dispatch_once(uint32_t cpu_id);
int task_scheduler_is_started(void);
uint64_t task_scheduler_ticks(void);
void task_start(void) __attribute__((noreturn));
void task_yield(void);
void task_preempt_timer_tick(void);
void task_preempt_timer_tick_from_cpl3(void);
void task_reschedule_point(void);
uint64_t task_cpl3_preemption_count(void);
void task_exit(void) __attribute__((noreturn));
extern struct task *current_task;

#endif
