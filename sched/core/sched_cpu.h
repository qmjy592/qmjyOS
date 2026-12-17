#ifndef QMJY_SCHED_CPU_H
#define QMJY_SCHED_CPU_H

/*
 * Per-CPU scheduler state.
 *
 * The scheduler keeps one state record per logical CPU: the run queue owned by
 * that CPU, the task currently running there, the idle context, tick counters
 * and a pending-reschedule flag driven by cross-core wakeups.
 *
 * This module is deliberately transport-neutral.  It never touches the LAPIC
 * itself; the caller installs an IPI transport with
 * qm_sched_cpu_set_ipi_transport().  Host tests install a counting stub, while
 * the x86_64 kernel wires the fixed-vector reschedule IPI.
 */

#include <stdint.h>
#include "qmjy/error.h"
#include "qmjy/spinlock.h"
#include "run_queue.h"

#define QM_SCHED_MAX_CPUS 16U

typedef struct qm_sched_cpu {
    uint32_t logical_id;
    qm_spinlock_t lock;
    qm_sched_run_queue_t ready;
    void *volatile current;
    void *volatile idle;
    volatile uint32_t online;
    volatile uint32_t started;
    volatile uint32_t resched_pending;
    volatile uint32_t resched_ipi_count;
    volatile uint32_t resched_remote_count;
    uint32_t quantum_elapsed;
    uint64_t tick_count;
    uint64_t switch_count;
    uint64_t migrated_in;
} qm_sched_cpu_t;

/* Sends the reschedule vector to a logical CPU. May be NULL (no transport). */
typedef qm_status_t (*qm_sched_ipi_fn)(void *context, uint32_t logical_id);

void qm_sched_cpu_init_all(void);
/*
 * Re-derives the scheduler view of CPU availability from the platform CPU-local
 * registry.  qm_sched_cpu_init_all() zeroes every per-CPU record, so callers
 * must run this after task_init() and before touching AP run queues.  Returns
 * the number of CPUs the scheduler considers online.
 */
uint32_t qm_sched_cpu_sync_online(void);
uint32_t qm_sched_cpu_online_count(void);
qm_sched_cpu_t *qm_sched_cpu(uint32_t logical_id);
qm_sched_cpu_t *qm_sched_cpu_current_or_null(void);
uint32_t qm_sched_cpu_logical_id(void);

void qm_sched_cpu_set_ipi_transport(qm_sched_ipi_fn fn, void *context);

qm_status_t qm_sched_cpu_set_online(uint32_t logical_id, int online);
int qm_sched_cpu_is_online(uint32_t logical_id);
qm_status_t qm_sched_cpu_set_started(uint32_t logical_id);
int qm_sched_cpu_is_started(uint32_t logical_id);

qm_status_t qm_sched_cpu_set_current(uint32_t logical_id, void *task);
void *qm_sched_cpu_current_task(uint32_t logical_id);

qm_status_t qm_sched_cpu_set_idle(uint32_t logical_id, void *task);
void *qm_sched_cpu_idle_task(uint32_t logical_id);

qm_status_t qm_sched_cpu_enqueue(uint32_t logical_id, void *task);
qm_status_t qm_sched_cpu_dequeue(uint32_t logical_id, void **out_task);
qm_status_t qm_sched_cpu_remove(uint32_t logical_id, void *task);
uint32_t qm_sched_cpu_runnable(uint32_t logical_id);
/* Raw ready-queue depth, excluding the running task (diagnostics and tests). */
uint32_t qm_sched_cpu_queue_count(uint32_t logical_id);

/*
 * Records a pending reschedule on the target CPU and, when the target is not
 * the caller's CPU, sends the reschedule IPI.  The pending flag is set even if
 * the transport reports failure so no wakeup is lost.
 */
qm_status_t qm_sched_cpu_resched(uint32_t logical_id);
qm_status_t qm_sched_cpu_consume_resched(uint32_t logical_id);
int qm_sched_cpu_resched_pending(uint32_t logical_id);

qm_status_t qm_sched_cpu_note_tick(uint32_t logical_id, uint64_t *out_ticks);
qm_status_t qm_sched_cpu_note_switch(uint32_t logical_id);
qm_status_t qm_sched_cpu_note_migration(uint32_t logical_id);

#endif
