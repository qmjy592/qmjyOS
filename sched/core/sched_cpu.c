#include "sched_cpu.h"

#include <stddef.h>
#include "qmjy/smp.h"

/*
 * Weak hook so the module also links in host tests that do not provide the
 * x86_64 CPU-local registry.  NULL means "logical CPU 0".
 */
extern qm_smp_cpu_local_t *qm_smp_cpu_local_current(void)
    __attribute__((weak));
extern qm_smp_cpu_local_t *qm_smp_cpu_local_by_index(uint32_t logical_id)
    __attribute__((weak));

static qm_sched_cpu_t g_sched_cpus[QM_SCHED_MAX_CPUS];
static qm_sched_ipi_fn g_ipi_fn;
static void *g_ipi_context;
static uint32_t g_initialized;

static int logical_id_valid(uint32_t logical_id)
{
    return logical_id < QM_SCHED_MAX_CPUS;
}

uint32_t qm_sched_cpu_logical_id(void)
{
    qm_smp_cpu_local_t *cpu;

    if (qm_smp_cpu_local_current == NULL)
        return 0U;
    cpu = qm_smp_cpu_local_current();
    if (cpu == NULL || !logical_id_valid(cpu->logical_id))
        return 0U;
    return cpu->logical_id;
}

void qm_sched_cpu_init_all(void)
{
    uint32_t i;

    for (i = 0U; i < QM_SCHED_MAX_CPUS; ++i) {
        qm_sched_cpu_t *cpu = &g_sched_cpus[i];
        qm_spinlock_init(&cpu->lock);
        qm_sched_run_queue_init(&cpu->ready);
        cpu->logical_id = i;
        cpu->current = NULL;
        cpu->idle = NULL;
        cpu->online = 0U;
        cpu->started = 0U;
        cpu->resched_pending = 0U;
        cpu->resched_ipi_count = 0U;
        cpu->resched_remote_count = 0U;
        cpu->quantum_elapsed = 0U;
        cpu->tick_count = 0U;
        cpu->switch_count = 0U;
        cpu->migrated_in = 0U;
    }
    g_sched_cpus[0].online = 1U;
    g_initialized = 1U;
}

uint32_t qm_sched_cpu_sync_online(void)
{
    uint32_t i;
    uint32_t online_cpus = 0U;

    if (!g_initialized)
        return 0U;
    for (i = 0U; i < QM_SCHED_MAX_CPUS; ++i) {
        int online = 0;

        if (i == 0U) {
            online = 1;
        } else if (qm_smp_cpu_local_by_index != NULL) {
            qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(i);
            if (cpu != NULL && cpu->registered != 0U && cpu->online != 0U)
                online = 1;
        }
        __atomic_store_n(&g_sched_cpus[i].online, online ? 1U : 0U,
                         __ATOMIC_RELEASE);
        if (online)
            ++online_cpus;
    }
    return online_cpus;
}

uint32_t qm_sched_cpu_online_count(void)
{
    uint32_t i;
    uint32_t count = 0U;

    for (i = 0U; i < QM_SCHED_MAX_CPUS; ++i) {
        if (__atomic_load_n(&g_sched_cpus[i].online, __ATOMIC_ACQUIRE) != 0U)
            ++count;
    }
    return count;
}

qm_sched_cpu_t *qm_sched_cpu(uint32_t logical_id)
{
    if (!g_initialized || !logical_id_valid(logical_id))
        return NULL;
    return &g_sched_cpus[logical_id];
}

qm_sched_cpu_t *qm_sched_cpu_current_or_null(void)
{
    return qm_sched_cpu(qm_sched_cpu_logical_id());
}

void qm_sched_cpu_set_ipi_transport(qm_sched_ipi_fn fn, void *context)
{
    g_ipi_fn = fn;
    g_ipi_context = context;
}

qm_status_t qm_sched_cpu_set_online(uint32_t logical_id, int online)
{
    qm_sched_cpu_t *cpu = qm_sched_cpu(logical_id);
    if (cpu == NULL)
        return QM_ERR_INVALID;
    __atomic_store_n(&cpu->online, online ? 1U : 0U, __ATOMIC_RELEASE);
    return QM_OK;
}

int qm_sched_cpu_is_online(uint32_t logical_id)
{
    if (!logical_id_valid(logical_id))
        return 0;
    return __atomic_load_n(&g_sched_cpus[logical_id].online,
                           __ATOMIC_ACQUIRE) != 0U;
}

qm_status_t qm_sched_cpu_set_started(uint32_t logical_id)
{
    qm_sched_cpu_t *cpu = qm_sched_cpu(logical_id);
    if (cpu == NULL)
        return QM_ERR_INVALID;
    __atomic_store_n(&cpu->started, 1U, __ATOMIC_RELEASE);
    return QM_OK;
}

int qm_sched_cpu_is_started(uint32_t logical_id)
{
    if (!logical_id_valid(logical_id))
        return 0;
    return __atomic_load_n(&g_sched_cpus[logical_id].started,
                           __ATOMIC_ACQUIRE) != 0U;
}

qm_status_t qm_sched_cpu_set_current(uint32_t logical_id, void *task)
{
    qm_sched_cpu_t *cpu = qm_sched_cpu(logical_id);
    if (cpu == NULL)
        return QM_ERR_INVALID;
    __atomic_store_n(&cpu->current, task, __ATOMIC_RELEASE);
    return QM_OK;
}

void *qm_sched_cpu_current_task(uint32_t logical_id)
{
    if (!logical_id_valid(logical_id))
        return NULL;
    return __atomic_load_n(&g_sched_cpus[logical_id].current,
                           __ATOMIC_ACQUIRE);
}

qm_status_t qm_sched_cpu_set_idle(uint32_t logical_id, void *task)
{
    qm_sched_cpu_t *cpu = qm_sched_cpu(logical_id);
    if (cpu == NULL)
        return QM_ERR_INVALID;
    __atomic_store_n(&cpu->idle, task, __ATOMIC_RELEASE);
    return QM_OK;
}

void *qm_sched_cpu_idle_task(uint32_t logical_id)
{
    if (!logical_id_valid(logical_id))
        return NULL;
    return __atomic_load_n(&g_sched_cpus[logical_id].idle,
                           __ATOMIC_ACQUIRE);
}

qm_status_t qm_sched_cpu_enqueue(uint32_t logical_id, void *task)
{
    if (!logical_id_valid(logical_id) || task == NULL)
        return QM_ERR_INVALID;
    return qm_sched_run_queue_enqueue(&g_sched_cpus[logical_id].ready, task);
}

qm_status_t qm_sched_cpu_dequeue(uint32_t logical_id, void **out_task)
{
    if (!logical_id_valid(logical_id) || out_task == NULL)
        return QM_ERR_INVALID;
    return qm_sched_run_queue_dequeue(&g_sched_cpus[logical_id].ready,
                                      out_task);
}

qm_status_t qm_sched_cpu_remove(uint32_t logical_id, void *task)
{
    if (!logical_id_valid(logical_id) || task == NULL)
        return QM_ERR_INVALID;
    return qm_sched_run_queue_remove(&g_sched_cpus[logical_id].ready, task);
}

uint32_t qm_sched_cpu_queue_count(uint32_t logical_id)
{
    if (!logical_id_valid(logical_id))
        return 0U;
    return qm_sched_run_queue_count(&g_sched_cpus[logical_id].ready);
}

uint32_t qm_sched_cpu_runnable(uint32_t logical_id)
{
    void *current;
    void *idle;
    uint32_t count;

    if (!logical_id_valid(logical_id))
        return 0U;
    count = qm_sched_run_queue_count(&g_sched_cpus[logical_id].ready);
    current = qm_sched_cpu_current_task(logical_id);
    idle = qm_sched_cpu_idle_task(logical_id);
    if (current != NULL && current != idle)
        ++count;
    return count;
}

qm_status_t qm_sched_cpu_resched(uint32_t logical_id)
{
    qm_sched_cpu_t *cpu;
    uint32_t self;

    if (!logical_id_valid(logical_id))
        return QM_ERR_INVALID;
    cpu = &g_sched_cpus[logical_id];
    __atomic_store_n(&cpu->resched_pending, 1U, __ATOMIC_RELEASE);

    self = qm_sched_cpu_logical_id();
    if (logical_id == self || g_ipi_fn == NULL)
        return QM_OK;

    /*
     * A CPU that has not entered its scheduler loop yet has no interrupt-return
     * path that can act on a reschedule, and its IDT/TSS/LAPIC may still be
     * under construction.  The pending flag above is enough: the AP consumes it
     * on its first dispatch step.  Sending the IPI anyway is what delivered
     * vector 0xF2 to an AP parked in the trampoline wait loop.
     */
    if (!qm_sched_cpu_is_started(logical_id))
        return QM_OK;

    __atomic_add_fetch(&cpu->resched_remote_count, 1U, __ATOMIC_ACQ_REL);
    __atomic_add_fetch(&cpu->resched_ipi_count, 1U, __ATOMIC_ACQ_REL);
    return g_ipi_fn(g_ipi_context, logical_id);
}

qm_status_t qm_sched_cpu_consume_resched(uint32_t logical_id)
{
    qm_sched_cpu_t *cpu;
    if (!logical_id_valid(logical_id))
        return QM_ERR_INVALID;
    cpu = &g_sched_cpus[logical_id];
    return __atomic_exchange_n(&cpu->resched_pending, 0U, __ATOMIC_ACQ_REL) != 0U
        ? QM_OK : QM_ERR_NOT_FOUND;
}

int qm_sched_cpu_resched_pending(uint32_t logical_id)
{
    if (!logical_id_valid(logical_id))
        return 0;
    return __atomic_load_n(&g_sched_cpus[logical_id].resched_pending,
                           __ATOMIC_ACQUIRE) != 0U;
}

qm_status_t qm_sched_cpu_note_tick(uint32_t logical_id, uint64_t *out_ticks)
{
    qm_sched_cpu_t *cpu;
    uint64_t ticks;

    if (!logical_id_valid(logical_id))
        return QM_ERR_INVALID;
    cpu = &g_sched_cpus[logical_id];
    ticks = __atomic_add_fetch(&cpu->tick_count, 1U, __ATOMIC_ACQ_REL);
    if (out_ticks != NULL)
        *out_ticks = ticks;
    return QM_OK;
}

qm_status_t qm_sched_cpu_note_switch(uint32_t logical_id)
{
    if (!logical_id_valid(logical_id))
        return QM_ERR_INVALID;
    __atomic_add_fetch(&g_sched_cpus[logical_id].switch_count, 1U,
                       __ATOMIC_ACQ_REL);
    return QM_OK;
}

qm_status_t qm_sched_cpu_note_migration(uint32_t logical_id)
{
    if (!logical_id_valid(logical_id))
        return QM_ERR_INVALID;
    __atomic_add_fetch(&g_sched_cpus[logical_id].migrated_in, 1U,
                       __ATOMIC_ACQ_REL);
    return QM_OK;
}
