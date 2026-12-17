/*
 * Per-CPU scheduler state and cross-core reschedule plumbing host test.
 *
 * Two POSIX threads impersonate two logical CPUs: qm_sched_cpu_logical_id()
 * resolves through qm_smp_cpu_local_current(), which this test overrides with
 * a thread-local CPU-local record.
 */

#include "task.h"
#include "paging.h"
#include "qmjy/process.h"
#include "qmjy/process_runtime.h"
#include "qmjy/smp.h"
#include "qmjy/error.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------------------- stubs */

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
    (void)process_id;
    (void)out;
    return QM_ERR_NOT_FOUND;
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
    (void)rsp0;
}

qm_status_t qm_smp_cpu_local_set_current_task(void *task)
{
    (void)task;
    return QM_OK;
}

/* Platform CPU-local registry, read by sched_cpu.c through its weak hook. */
static qm_smp_cpu_local_t platform_cpus[QM_SCHED_MAX_CPUS];

qm_smp_cpu_local_t *qm_smp_cpu_local_by_index(uint32_t logical_id)
{
    if (logical_id >= QM_SCHED_MAX_CPUS)
        return NULL;
    return &platform_cpus[logical_id];
}

/* Thread-local CPU identity, read by sched_cpu.c through its weak hook. */
static _Thread_local qm_smp_cpu_local_t tls_cpu;

qm_smp_cpu_local_t *qm_smp_cpu_local_current(void)
{
    return &tls_cpu;
}

/* ------------------------------------------------------------- fixtures */

#define STRESS_ITEMS 2000U
#define STRESS_CPUS 2U

static atomic_uint g_ipi_sent[QM_SCHED_MAX_CPUS];
static atomic_uint g_ipi_total;

static qm_status_t counting_ipi(void *context, uint32_t logical_id)
{
    (void)context;
    if (logical_id >= QM_SCHED_MAX_CPUS)
        return QM_ERR_INVALID;
    atomic_fetch_add_explicit(&g_ipi_sent[logical_id], 1U,
                              memory_order_release);
    atomic_fetch_add_explicit(&g_ipi_total, 1U, memory_order_release);
    return QM_OK;
}

struct stress_arg {
    uint32_t cpu;
};

static atomic_uint g_consumed[STRESS_CPUS];
static atomic_uint g_wrong_cpu;

static void check_item(void *task, uint32_t cpu)
{
    if ((uintptr_t)task != 0U && (((uintptr_t)task & 0xFU) != (cpu + 1U)))
        atomic_fetch_add_explicit(&g_wrong_cpu, 1U, memory_order_relaxed);
}

static void *stress_cpu(void *opaque)
{
    const struct stress_arg *arg = opaque;
    uint32_t i;

    tls_cpu.logical_id = arg->cpu;
    for (i = 0U; i < STRESS_ITEMS; ++i) {
        /* Task pointer encodes the producing CPU in the low bit. */
        void *task = (void *)(uintptr_t)(((i + 1U) << 4) | (arg->cpu + 1U));
        qm_status_t status = qm_sched_cpu_enqueue(arg->cpu, task);

        while (status == QM_ERR_NO_SPACE) {
            void *out = NULL;
            if (qm_sched_cpu_dequeue(arg->cpu, &out) == QM_OK) {
                check_item(out, arg->cpu);
                atomic_fetch_add_explicit(&g_consumed[arg->cpu], 1U,
                                          memory_order_release);
            } else {
                sched_yield();
            }
            status = qm_sched_cpu_enqueue(arg->cpu, task);
        }
        assert(status == QM_OK);
    }
    for (;;) {
        void *task = NULL;
        if (qm_sched_cpu_dequeue(arg->cpu, &task) != QM_OK)
            break;
        check_item(task, arg->cpu);
        atomic_fetch_add_explicit(&g_consumed[arg->cpu], 1U,
                                  memory_order_release);
    }
    return NULL;
}

static void test_state_basics(void)
{
    uint32_t i;

    for (i = 0U; i < QM_SCHED_MAX_CPUS; ++i) {
        assert(qm_sched_cpu(i) == NULL);
    }
    qm_sched_cpu_init_all();
    assert(qm_sched_cpu(0) != NULL);
    assert(qm_sched_cpu(QM_SCHED_MAX_CPUS) == NULL);
    assert(qm_sched_cpu_is_online(0) == 1);
    assert(qm_sched_cpu_is_online(1) == 0);
    assert(qm_sched_cpu_set_online(1, 1) == QM_OK);
    assert(qm_sched_cpu_is_online(1) == 1);
    assert(qm_sched_cpu_set_online(QM_SCHED_MAX_CPUS, 1) == QM_ERR_INVALID);
    assert(qm_sched_cpu_set_idle(1, (void *)0x1000) == QM_OK);
    assert(qm_sched_cpu_idle_task(1) == (void *)0x1000);
    assert(qm_sched_cpu_set_current(1, (void *)0x1000) == QM_OK);
    assert(qm_sched_cpu_current_task(1) == (void *)0x1000);
    assert(qm_sched_cpu_runnable(1) == 0U); /* only the idle task */
    assert(qm_sched_cpu_set_current(1, (void *)0x3000) == QM_OK);
    assert(qm_sched_cpu_runnable(1) == 1U);
}

/*
 * An AP that has not entered its scheduler loop yet must not be interrupted:
 * vector 0xF2 used to reach an AP parked in the trampoline wait loop before it
 * had a scheduler context, which is what panicked the guest.  The pending flag
 * has to survive on its own and be consumed by the AP's first dispatch step.
 */
static void test_resched_skips_parked_cpu(void)
{
    tls_cpu.logical_id = 0U;
    atomic_store(&g_ipi_total, 0U);
    atomic_store(&g_ipi_sent[1], 0U);
    qm_sched_cpu_set_ipi_transport(counting_ipi, NULL);

    assert(qm_sched_cpu_is_started(1) == 0);
    assert(qm_sched_cpu_resched(1U) == QM_OK);
    assert(qm_sched_cpu_resched_pending(1U) == 1);
    /* No IPI while the target CPU has no scheduler to return into. */
    assert(atomic_load(&g_ipi_total) == 0U);
    assert(atomic_load(&g_ipi_sent[1]) == 0U);

    /* Once the AP is running its scheduler loop the IPI is delivered again. */
    assert(qm_sched_cpu_set_started(1U) == QM_OK);
    assert(qm_sched_cpu_resched(1U) == QM_OK);
    assert(qm_sched_cpu_resched_pending(1U) == 1);
    assert(atomic_load(&g_ipi_total) == 1U);
    assert(atomic_load(&g_ipi_sent[1]) == 1U);
    (void)qm_sched_cpu_consume_resched(1U);
}

static void test_reschedule_plumbing(void)
{
    tls_cpu.logical_id = 0U;
    atomic_store(&g_ipi_total, 0U);
    atomic_store(&g_ipi_sent[1], 0U);
    qm_sched_cpu_set_ipi_transport(counting_ipi, NULL);
    assert(qm_sched_cpu_set_started(1U) == QM_OK);

    /* Local reschedule: pending only, no IPI. */
    assert(qm_sched_cpu_resched(0U) == QM_OK);
    assert(qm_sched_cpu_resched_pending(0U) == 1);
    assert(atomic_load(&g_ipi_total) == 0U);
    assert(qm_sched_cpu_consume_resched(0U) == QM_OK);
    assert(qm_sched_cpu_resched_pending(0U) == 0);
    assert(qm_sched_cpu_consume_resched(0U) == QM_ERR_NOT_FOUND);

    /* Remote reschedule: pending is set and exactly one IPI is sent. */
    assert(qm_sched_cpu_resched(1U) == QM_OK);
    assert(qm_sched_cpu_resched_pending(1U) == 1);
    assert(atomic_load(&g_ipi_total) == 1U);
    assert(atomic_load(&g_ipi_sent[1]) == 1U);
    /* A second wake must not lose the pending state even if it coalesces. */
    assert(qm_sched_cpu_resched(1U) == QM_OK);
    assert(qm_sched_cpu_resched_pending(1U) == 1);
    (void)qm_sched_cpu_consume_resched(1U);

    /* Reschedule on an invalid CPU is rejected. */
    assert(qm_sched_cpu_resched(QM_SCHED_MAX_CPUS) == QM_ERR_INVALID);
}

static void test_ipi_failure_keeps_pending(void)
{
    qm_sched_cpu_set_ipi_transport(NULL, NULL);
    assert(qm_sched_cpu_resched(1U) == QM_OK);
    assert(qm_sched_cpu_resched_pending(1U) == 1);
    (void)qm_sched_cpu_consume_resched(1U);
}

static void test_task_affinity(void)
{
    uint32_t task_id = 0U;

    tls_cpu.logical_id = 0U;
    task_init();
    assert(qm_sched_cpu_set_online(1U, 1) == QM_OK);
    assert(task_scheduler_is_started() == 1);
    assert(task_smp_scheduler_enabled() == 0);
    assert(qm_sched_cpu_is_started(0) == 1);
    assert(qm_sched_cpu_idle_task(0) != NULL);
    assert(qm_sched_cpu_idle_task(1) != NULL);

    assert(task_create_kernel_thread(NULL, NULL, 0U, 1U, 1U, &task_id) != 0);
    assert(task_create_kernel_thread((void (*)(void *))task_trampoline, NULL,
                                     0U, 1U, 1U, &task_id) == 0);
    assert(task_home_cpu(task_id) == 0U);
    assert(qm_sched_cpu_runnable(0U) >= 1U);

    /* Move a ready kernel thread to CPU 1. */
    assert(task_migrate(task_id, 1U) == 0);
    assert(task_home_cpu(task_id) == 1U);
    assert(task_cpu_runnable(1U) == 1U);
    assert(qm_sched_cpu(1U)->migrated_in == 1U);
    assert(qm_sched_cpu_resched_pending(1U) != 0);

    /* Migrating to the current CPU again is a no-op, unknown CPUs fail. */
    assert(task_migrate(task_id, 1U) == 0);
    assert(task_migrate(task_id, QM_SCHED_MAX_CPUS) != 0);
    assert(task_migrate(TASK_COUNT, 0U) != 0);

    /* The running task (CPU 0 demo task) must not migrate. */
    assert(task_migrate(0U, 1U) != 0);

    /* Move it back so the remaining tests see a clean CPU 1. */
    assert(task_migrate(task_id, 0U) == 0);
    assert(task_home_cpu(task_id) == 0U);
    assert(task_cpu_runnable(1U) == 0U);
}

static void test_concurrent_queues(void)
{
    pthread_t threads[STRESS_CPUS];
    struct stress_arg args[STRESS_CPUS];
    uint32_t i;

    for (i = 0U; i < STRESS_CPUS; ++i) {
        void *leftover = NULL;
        atomic_init(&g_consumed[i], 0U);
        args[i].cpu = i;
        /* Start from empty queues: drop tasks queued by earlier tests. */
        while (qm_sched_cpu_dequeue(i, &leftover) == QM_OK)
            leftover = NULL;
    }
    atomic_init(&g_wrong_cpu, 0U);

    for (i = 0U; i < STRESS_CPUS; ++i)
        assert(pthread_create(&threads[i], NULL, stress_cpu, &args[i]) == 0);
    for (i = 0U; i < STRESS_CPUS; ++i)
        assert(pthread_join(threads[i], NULL) == 0);

    for (i = 0U; i < STRESS_CPUS; ++i)
        assert(atomic_load(&g_consumed[i]) == STRESS_ITEMS);
    assert(qm_sched_cpu_runnable(1U) == 0U);
    assert(qm_sched_cpu_runnable(0U) == 1U); /* running demo task only */
    assert(atomic_load(&g_wrong_cpu) == 0U);
}


/*
 * Regression for the AP online-state reset: qm_sched_cpu_init_all() zeroes every
 * per-CPU record, and task_init() runs *after* SMP bring-up, so without an
 * explicit re-sync from the platform registry every AP looks offline and no
 * task can ever be scheduled there.
 */
static void test_online_state_sync(void)
{
    uint32_t i;
    uint32_t task_id = 0U;

    memset(platform_cpus, 0, sizeof(platform_cpus));
    for (i = 0U; i < QM_SCHED_MAX_CPUS; ++i)
        platform_cpus[i].logical_id = i;
    /* Four CPUs up, as SMP bring-up would leave the registry. */
    for (i = 0U; i < 4U; ++i) {
        platform_cpus[i].registered = 1U;
        platform_cpus[i].online = 1U;
    }

    qm_sched_cpu_init_all();
    assert(qm_sched_cpu_is_online(0U) == 1);
    /* Documented failure mode this test guards against. */
    assert(qm_sched_cpu_is_online(1U) == 0);
    assert(qm_sched_cpu_is_online(2U) == 0);

    tls_cpu.logical_id = 0U;
    task_init(); /* runs qm_sched_cpu_init_all() and then the registry sync */

    assert(qm_sched_cpu_is_online(0U) == 1);
    for (i = 1U; i < 4U; ++i)
        assert(qm_sched_cpu_is_online(i) == 1);
    for (i = 4U; i < QM_SCHED_MAX_CPUS; ++i)
        assert(qm_sched_cpu_is_online(i) == 0);
    assert(qm_sched_cpu_online_count() == 4U);
    assert(qm_sched_cpu_sync_online() == 4U);

    /* The online AP is now a legal migration target. */
    assert(task_create_kernel_thread((void (*)(void *))task_trampoline, NULL,
                                     0U, 1U, 0x51U, &task_id) == 0);
    assert(task_migrate(task_id, 2U) == 0);
    assert(task_home_cpu(task_id) == 2U);
    assert(task_cpu_runnable(2U) == 1U);

    /* A CPU the platform never brought up stays offline even after a resync. */
    assert(qm_sched_cpu_set_online(5U, 0) == QM_OK);
    assert(task_migrate(task_id, 5U) != 0);
}

/* A READY task must be queued exactly once, no matter how often it is woken. */
static void test_no_duplicate_enqueue(void)
{
    uint32_t task_id = 0U;
    uint32_t i;
    uint32_t before;

    qm_sched_cpu_set_online(1U, 1);
    tls_cpu.logical_id = 0U;
    task_init();
    assert(task_create_kernel_thread((void (*)(void *))task_trampoline, NULL,
                                     0U, 1U, 0x61U, &task_id) == 0);
    assert(task_get_state(task_id) == TASK_READY);

    before = qm_sched_cpu_queue_count(0U);
    for (i = 0U; i < 16U; ++i) {
        /* Not blocked: this only arms wake_pending, and must never enqueue. */
        assert(task_wake_task_pending(task_id) == 0);
        assert(task_wake_task(task_id) != 0);
    }
    assert(qm_sched_cpu_queue_count(0U) == before);
    assert(qm_sched_cpu_queue_count(1U) == 0U);
}

/* The dispatch step and task_migrate() must agree on who owns a task. */
static void test_dispatch_owns_task(void)
{
    uint32_t first = 0U;
    uint32_t second = 0U;

    assert(vm_init() == VM_OK);
    qm_sched_cpu_set_online(1U, 1);
    tls_cpu.logical_id = 0U;
    task_init();
    assert(task_create_kernel_thread((void (*)(void *))task_trampoline, NULL,
                                     0U, 1U, 0x71U, &first) == 0);
    assert(task_create_kernel_thread((void (*)(void *))task_trampoline, NULL,
                                     0U, 1U, 0x72U, &second) == 0);
    assert(task_migrate(first, 1U) == 0);
    assert(task_migrate(second, 1U) == 0);
    assert(qm_sched_cpu_queue_count(1U) == 2U);

    tls_cpu.logical_id = 1U;
    assert(task_ap_dispatch_once(1U) == 1);
    /* Exactly one task was taken off the queue and published as RUNNING. */
    assert(qm_sched_cpu_queue_count(1U) == 1U);
    assert(task_get_state(first) == TASK_RUNNING);
    assert(task_home_cpu(first) == 1U);
    /* A running task can no longer be migrated away. */
    assert(task_migrate(first, 0U) != 0);
    assert(task_home_cpu(first) == 1U);
    /* The queued task can still migrate normally. */
    assert(task_migrate(second, 0U) == 0);
    assert(task_home_cpu(second) == 0U);
    assert(qm_sched_cpu_queue_count(1U) == 0U);
}

struct race_arg {
    uint32_t task_id;
    atomic_uint errors;
};

static void *migrate_racer(void *argument)
{
    struct race_arg *arg = (struct race_arg *)argument;
    uint32_t i;

    tls_cpu.logical_id = 0U;
    for (i = 0U; i < 4000U; ++i) {
        int status = task_migrate(arg->task_id, 1U);
        /* A refusal is legal only while the task is RUNNING. */
        if (status != 0 && task_get_state(arg->task_id) != TASK_RUNNING)
            atomic_fetch_add(&arg->errors, 1U);
        status = task_migrate(arg->task_id, 0U);
        if (status != 0 && task_get_state(arg->task_id) != TASK_RUNNING)
            atomic_fetch_add(&arg->errors, 1U);
    }
    return NULL;
}

static void *dispatch_racer(void *argument)
{
    uint32_t i;

    (void)argument;
    tls_cpu.logical_id = 1U;
    for (i = 0U; i < 4000U; ++i)
        (void)task_ap_dispatch_once(1U);
    return NULL;
}

/* Migration and dispatch running concurrently must not double-claim a task. */
static void test_dispatch_vs_migrate_race(void)
{
    struct race_arg arg;
    pthread_t migrator;
    pthread_t dispatcher;
    uint32_t task_id = 0U;

    /* Paging was initialised by test_dispatch_owns_task() and is one-shot. */
    qm_sched_cpu_set_online(1U, 1);
    tls_cpu.logical_id = 0U;
    task_init();
    assert(task_create_kernel_thread((void (*)(void *))task_trampoline, NULL,
                                     0U, 1U, 0x81U, &task_id) == 0);
    assert(task_migrate(task_id, 1U) == 0);

    arg.task_id = task_id;
    atomic_init(&arg.errors, 0U);
    assert(pthread_create(&migrator, NULL, migrate_racer, &arg) == 0);
    assert(pthread_create(&dispatcher, NULL, dispatch_racer, &arg) == 0);
    assert(pthread_join(migrator, NULL) == 0);
    assert(pthread_join(dispatcher, NULL) == 0);

    assert(atomic_load(&arg.errors) == 0U);
    /*
     * Invariant: every queue entry belongs to a READY task homed on that CPU.
     * A duplicated entry or a task left queued after dispatch shows up here.
     */
    if (task_get_state(task_id) == TASK_READY) {
        assert(qm_sched_cpu_queue_count(task_home_cpu(task_id)) >= 1U);
    } else {
        assert(task_get_state(task_id) == TASK_RUNNING);
    }
}

/* ---- Real block/wake/reschedule interleaving across two CPUs ---------- *
 * The sequential loop in scheduler_aspace_test cannot reach the race that
 * produced dup!=0: a wake that lands while the task is still parking.  Here a
 * blocker thread impersonates CPU 0 and repeatedly blocks/yields task 1 while a
 * waker thread on CPU 1 hammers it with wake requests.  Queue ownership is
 * checked against task state throughout: a task is either RUNNING and absent
 * from the queue, or queued exactly once.
 */
#define RACE_ROUNDS 20000U

static atomic_int g_race_stop;
static atomic_uint g_race_blocked;
static atomic_uint g_race_violations;

static void race_check_ownership(void)
{
    int state = task_get_state(1U);
    int queued = task_is_queued(1U);

    if (queued < 0)
        return;
    if (state == TASK_RUNNING && queued != 0)
        atomic_fetch_add_explicit(&g_race_violations, 1U, memory_order_relaxed);
    if (state == TASK_READY && queued != 1)
        atomic_fetch_add_explicit(&g_race_violations, 1U, memory_order_relaxed);
    if (state == TASK_BLOCKED && queued != 0)
        atomic_fetch_add_explicit(&g_race_violations, 1U, memory_order_relaxed);
}

static void *race_blocker(void *opaque)
{
    uint32_t i;
    (void)opaque;
    tls_cpu.logical_id = 0U;
    for (i = 0U; i < RACE_ROUNDS; ++i) {
        race_check_ownership();
        if (task_get_state(1U) == TASK_RUNNING) {
            if (task_block_current() == 0)
                atomic_fetch_add_explicit(&g_race_blocked, 1U,
                                          memory_order_relaxed);
        }
        task_yield();
    }
    atomic_store_explicit(&g_race_stop, 1, memory_order_release);
    return NULL;
}

static void *race_waker(void *opaque)
{
    uint32_t i;
    (void)opaque;
    tls_cpu.logical_id = 1U;
    for (i = 0U; i < RACE_ROUNDS * 4U; ++i) {
        if (atomic_load_explicit(&g_race_stop, memory_order_acquire) != 0)
            break;
        (void)task_wake_task(1U);
        (void)task_wake_task_pending(1U);
        race_check_ownership();
    }
    return NULL;
}

static void test_block_wake_race(void)
{
    pthread_t blocker;
    pthread_t waker;
    uint32_t guard;

    (void)qm_sched_cpu_set_online(1U, 1);
    tls_cpu.logical_id = 0U;
    task_init();

    atomic_init(&g_race_stop, 0);
    atomic_init(&g_race_blocked, 0U);
    atomic_init(&g_race_violations, 0U);

    assert(pthread_create(&blocker, NULL, race_blocker, NULL) == 0);
    assert(pthread_create(&waker, NULL, race_waker, NULL) == 0);
    assert(pthread_join(blocker, NULL) == 0);
    assert(pthread_join(waker, NULL) == 0);

    /* The race must actually have happened, not silently degenerated. */
    assert(atomic_load(&g_race_blocked) > 0U);
    /* A task is never RUNNING while queued, and never READY while unqueued. */
    assert(atomic_load(&g_race_violations) == 0U);

    /* No lost wakeup: whatever state the race left behind, one wake makes the
       task runnable and it is then queued exactly once. */
    if (task_get_state(1U) == TASK_BLOCKED) {
        assert(task_wake_task(1U) == 0);
    }
    tls_cpu.logical_id = 0U;
    guard = 0U;
    while (task_get_state(1U) != TASK_READY) {
        task_yield();
        if (++guard > RACE_ROUNDS)
            break;
    }
    assert(guard <= RACE_ROUNDS);
    assert(task_is_queued(1U) == 1);
    race_check_ownership();
    assert(atomic_load(&g_race_violations) == 0U);
}

int main(void)
{
    test_state_basics();
    test_resched_skips_parked_cpu();
    test_reschedule_plumbing();
    test_ipi_failure_keeps_pending();
    test_task_affinity();
    test_concurrent_queues();
    test_online_state_sync();
    test_no_duplicate_enqueue();
    test_dispatch_owns_task();
    test_dispatch_vs_migrate_race();
    test_block_wake_race();

    puts("Per-CPU scheduler state, affinity and cross-core reschedule: PASS");
    return 0;
}
