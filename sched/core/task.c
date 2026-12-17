#include "task.h"
#include "sched_cpu.h"
#include "sched_stress.h"
#include "serial.h"
#include "paging.h"
#include "qmjy/smp.h"
#include "qmjy/spinlock.h"
#include <stddef.h>
#include <stdint.h>

#define TASK_MAX 32U
#define TASK_READY_QUEUE_MAX 64U
#define TASK_KERNEL_STACK_SIZE 16384U
#define TASK_USER_STACK_SIZE 16384U
#define TASK_STACK_CANARY 0x51574F4B53544143ULL
#define TASK_USER_BASE 0x0000000000400000ULL
#define TASK_KERNEL_DEMO_COUNT 2U
#define TASK_USER_PROCESS_SLOTS 8U
#define TASK_DYNAMIC_KERNEL_SLOTS 16U
#define TASK_SLICE_TICKS 10U
#define TASK_SMP_SCHED_INIT_TIMEOUT_MS 10000U

enum {
    TASK_STATE_UNUSED = 0,
    TASK_STATE_READY = 1,
    TASK_STATE_RUNNING = 2,
    TASK_STATE_BLOCKED = 3,
    TASK_STATE_EXITED = 4
};

typedef struct task_ready_entry {
    uint32_t task_id;
    uint32_t home_cpu;
} task_ready_entry_t;

typedef struct task_slot {
    uint32_t state;
    uint32_t home_cpu;
    uint32_t run_count;
    uint32_t wake_pending;
    uint32_t migrate_target;
    uint32_t wake_tick;
    uint64_t stack_base;
    uint64_t stack_size;
    uint64_t context_rsp;
    uint64_t address_space;
    uint64_t handle;
    void (*entry)(void *);
    void *argument;
    uint32_t heartbeat;
} task_slot_t;

static task_slot_t g_tasks[TASK_MAX];
static uint64_t g_kernel_stack_next;
static uint64_t g_user_stack_next;
static uint64_t g_user_stack_limit;
static uint64_t g_task_return_stub_rsp;
static uint32_t g_current_task[QM_SCHED_MAX_CPUS];
static uint32_t g_boot_cpu_id;
static volatile uint64_t g_scheduler_ticks;
static volatile uint32_t g_scheduler_started;
static volatile uint32_t g_smp_scheduler_enabled;
static volatile uint32_t g_dynamic_kernel_used;
static volatile uint64_t g_context_switches[QM_SCHED_MAX_CPUS];
static volatile uint64_t g_smp_demo_runs[QM_SCHED_MAX_CPUS];
static task_ready_entry_t g_ready_queue[QM_SCHED_MAX_CPUS][TASK_READY_QUEUE_MAX];
static uint32_t g_ready_head[QM_SCHED_MAX_CPUS];
static uint32_t g_ready_count[QM_SCHED_MAX_CPUS];
static qm_spinlock_t g_task_lock;
static qm_spinlock_t g_ready_lock;
static uint32_t g_next_task_id;
static task_switch_hook_t g_switch_hook;
static task_destroy_hook_t g_destroy_hook;

static void task_putc(char c)
{
    char buffer[2];
    buffer[0] = c;
    buffer[1] = '\0';
    serial_puts(buffer);
}

static void task_put_dec(uint64_t value)
{
    char buffer[21];
    uint32_t i = sizeof(buffer) - 1U;

    buffer[i] = '\0';
    if (value == 0U) {
        task_putc('0');
        return;
    }
    while (value != 0U && i > 0U) {
        buffer[--i] = (char)('0' + (char)(value % 10U));
        value /= 10U;
    }
    serial_puts(&buffer[i]);
}

static void task_serial_hex32(uint32_t value)
{
    char buffer[11];
    static const char digits[] = "0123456789ABCDEF";
    uint32_t i;

    buffer[0] = '0';
    buffer[1] = 'x';
    for (i = 0U; i < 8U; ++i)
        buffer[2U + i] = digits[(value >> (28U - 4U * i)) & 0xFU];
    buffer[10] = '\0';
    serial_puts(buffer);
}

/*
 * Weak invariant hooks.  They are defined only by the optional SMP stress
 * harness, so a normal build resolves them to address 0 and the scheduler never
 * pays for the bookkeeping that only a stress run consumes.
 */
void qm_smp_stress_note_bad_dequeue(void) __attribute__((weak));
void qm_smp_stress_note_dup_enqueue(void) __attribute__((weak));
void qm_smp_stress_note_stale_home(void) __attribute__((weak));
void qm_smp_stress_note_wake_requeue_failed(void) __attribute__((weak));

#define TASK_NOTE_HOOK(hook)                                                   \
    do {                                                                       \
        if (hook != 0)                                                         \
            hook();                                                            \
    } while (0)

static int task_slot_valid(uint32_t task_id)
{
    return task_id != TASK_INVALID_ID && task_id < TASK_MAX;
}

static void task_ready_queue_reset(uint32_t cpu)
{
    g_ready_head[cpu] = 0U;
    g_ready_count[cpu] = 0U;
}

/*
 * Both helpers below run with g_ready_lock held by the caller.
 *
 * The flags field carries the current task id and the scheduler started flag.
 * Keeping the flag inside the same word as the switching task means a CPU that
 * observes a non-zero owner word also observes started=1.
 */
static uint32_t task_ready_enqueue_locked(uint32_t cpu, uint32_t task_id)
{
    if (cpu >= QM_SCHED_MAX_CPUS)
        return 1U;
    if (g_ready_count[cpu] >= TASK_READY_QUEUE_MAX)
        return 1U;
    {
        uint32_t slot = (g_ready_head[cpu] + g_ready_count[cpu]) % TASK_READY_QUEUE_MAX;

        g_ready_queue[cpu][slot].task_id = task_id;
        g_ready_queue[cpu][slot].home_cpu = g_tasks[task_id].home_cpu;
        ++g_ready_count[cpu];
    }
    return 0U;
}

static uint32_t task_ready_dequeue_locked(uint32_t cpu, uint32_t *task_id)
{
    task_ready_entry_t *entry;

    if (cpu >= QM_SCHED_MAX_CPUS || task_id == 0)
        return 1U;
    if (g_ready_count[cpu] == 0U)
        return 1U;

    entry = &g_ready_queue[cpu][g_ready_head[cpu]];
    *task_id = entry->task_id;
    /*
     * A migration may have re-homed the task while this entry was queued.  The
     * queue is only a hint; home_cpu is revalidated by the dispatcher while it
     * still holds the task table lock.
     */
    if (entry->home_cpu != g_tasks[*task_id].home_cpu)
        TASK_NOTE_HOOK(qm_smp_stress_note_stale_home);
    g_ready_head[cpu] = (g_ready_head[cpu] + 1U) % TASK_READY_QUEUE_MAX;
    --g_ready_count[cpu];
    return 0U;
}

void task_set_switch_hook(task_switch_hook_t hook)
{
    g_switch_hook = hook;
}

void task_set_destroy_hook(task_destroy_hook_t hook)
{
    g_destroy_hook = hook;
}

void task_init(void)
{
    uint32_t i;

    g_boot_cpu_id = qm_smp_current_cpu_id();
    qm_spinlock_init(&g_task_lock);
    qm_spinlock_init(&g_ready_lock);
    g_kernel_stack_next = (uint64_t)(uintptr_t)&g_task_kernel_stack_pool[0];
    g_user_stack_next = (uint64_t)(uintptr_t)&g_user_stack_pool[0];
    g_user_stack_limit = g_user_stack_next +
                         (uint64_t)TASK_USER_STACK_SIZE * TASK_USER_PROCESS_SLOTS;
    g_task_return_stub_rsp = (uint64_t)(uintptr_t)&g_task_return_stub[0];
    g_scheduler_ticks = 0U;
    g_scheduler_started = 0U;
    g_dynamic_kernel_used = 0U;
    g_next_task_id = 0U;
    for (i = 0U; i < TASK_MAX; ++i) {
        g_tasks[i].state = TASK_STATE_UNUSED;
        g_tasks[i].home_cpu = 0U;
        g_tasks[i].run_count = 0U;
        g_tasks[i].wake_pending = 0U;
        g_tasks[i].migrate_target = TASK_INVALID_ID;
        g_tasks[i].stack_base = 0U;
        g_tasks[i].stack_size = 0U;
        g_tasks[i].context_rsp = 0U;
        g_tasks[i].address_space = 0U;
        g_tasks[i].handle = 0U;
        g_tasks[i].entry = 0;
        g_tasks[i].argument = 0;
        g_tasks[i].heartbeat = 0U;
    }
    for (i = 0U; i < QM_SCHED_MAX_CPUS; ++i) {
        g_current_task[i] = TASK_INVALID_ID;
        g_context_switches[i] = 0U;
        g_smp_demo_runs[i] = 0U;
        task_ready_queue_reset(i);
    }
    g_switch_hook = 0;
    g_destroy_hook = 0;
    g_smp_scheduler_enabled = task_smp_scheduler_compile_enabled();
    serial_puts("[TASK] initialized.\n");

    if (task_create_kernel_thread(task_bootstrap_entry, 0, 0U,
                                  TASK_HANDLE_BOOTSTRAP, TASK_HANDLE_SELF, 0) != 0)
        task_halt();

#if defined(QM_SMP_SCHED_ENABLED)
    if (task_smp_scheduler_enabled()) {
        serial_puts("[TASK] SMP scheduler enabled; waiting for AP online state.\n");
        if (task_smp_wait_for_aps() != 0)
            task_halt();
        if (task_create_ap_selftest() != 0)
            task_halt();
        if (task_create_smp_demos() != 0)
            task_halt();
    }
#endif
}

uint32_t task_current_id(void)
{
    uint32_t cpu = qm_smp_current_cpu_id();

    if (cpu >= QM_SCHED_MAX_CPUS)
        return TASK_INVALID_ID;
    return g_current_task[cpu];
}

uint64_t task_context_switch_count(void)
{
    uint32_t cpu = qm_smp_current_cpu_id();

    if (cpu >= QM_SCHED_MAX_CPUS)
        return 0U;
    return g_context_switches[cpu];
}

uint64_t task_scheduler_ticks(void)
{
    return __atomic_load_n(&g_scheduler_ticks, __ATOMIC_ACQUIRE);
}

/*
 * The tick counter is global on purpose: user processes and the millisecond
 * sleep queue are compared against it from every CPU.  It only has to move
 * forward, so a monotonic fetch-and-add is enough and no extra lock is taken on
 * the timer path.
 */
void task_timer_tick(void)
{
    __atomic_add_fetch(&g_scheduler_ticks, 1U, __ATOMIC_RELAXED);
}

void task_scheduler_start(void)
{
    __atomic_store_n(&g_scheduler_started, 1U, __ATOMIC_RELEASE);
    while (__atomic_load_n(&g_scheduler_started, __ATOMIC_ACQUIRE) != 0U)
        __asm__ volatile("pause");
}

int task_scheduler_is_started(void)
{
    return __atomic_load_n(&g_scheduler_started, __ATOMIC_ACQUIRE) != 0U;
}

int task_smp_scheduler_enabled(void)
{
    return __atomic_load_n(&g_smp_scheduler_enabled, __ATOMIC_ACQUIRE) != 0U;
}

int task_smp_scheduler_compile_enabled(void)
{
#if defined(QM_SMP_SCHED_ENABLED)
    return 1;
#else
    return 0;
#endif
}

void task_reschedule_point(void)
{
    if (!task_smp_scheduler_enabled())
        return;
    __asm__ volatile("int $0x81");
}

uint32_t task_heartbeat(uint32_t task_id)
{
    uintptr_t flags;
    uint32_t value = 0U;

    if (!task_slot_valid(task_id))
        return 0U;
    flags = qm_spin_lock_irqsave(&g_task_lock);
    value = g_tasks[task_id].heartbeat;
    qm_spin_unlock_irqrestore(&g_task_lock, flags);
    return value;
}

uint64_t task_switch_count(uint32_t cpu)
{
    if (cpu >= QM_SCHED_MAX_CPUS)
        return 0U;
    return g_context_switches[cpu];
}

uint32_t task_smp_online_count(void)
{
    uint32_t cpu;
    uint32_t online = 0U;

    for (cpu = 0U; cpu < QM_SCHED_MAX_CPUS; ++cpu) {
        if (qm_sched_cpu_is_online(cpu))
            ++online;
    }
    return online;
}

uint32_t task_smp_self_test_runs(uint32_t cpu)
{
    if (cpu >= QM_SCHED_MAX_CPUS)
        return 0U;
    return (uint32_t)__atomic_load_n(&g_smp_demo_runs[cpu], __ATOMIC_ACQUIRE);
}

#else

/* ... truncated tail, see below ... */
#endif
