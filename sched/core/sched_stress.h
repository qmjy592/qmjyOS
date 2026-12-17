#ifndef QMJY_SCHED_STRESS_H
#define QMJY_SCHED_STRESS_H

/*
 * The harness is part of every SMP-scheduler kernel on purpose.  The functional
 * run and the stress run then use the very same image: the per-AP boot path,
 * the reschedule IPI and the scheduler are exercised under the load that would
 * expose a lost wakeup or a duplicate dispatch, instead of being validated in
 * two different binaries.  A build without SMP scheduling keeps it out
 * completely, so the single-core boot path is untouched.
 */
#ifndef QM_SMP_STRESS
#if defined(QMjy_SMP_SCHED_ENABLED) && (QMjy_SMP_SCHED_ENABLED != 0)
#define QM_SMP_STRESS 1
#endif
#endif

/*
 * Stage 3 SMP stress harness.
 *
 * The module is compiled into the kernel only when the build passes
 * SMP_STRESS=1 (which implies SMP_SCHED=1).  It exercises the paths that the
 * functional QEMU run does not: long-running multi-core load, a reschedule IPI
 * storm, forced task migration, block/wake churn and scheduler lock contention,
 * while counting the failures that would otherwise be silent:
 *
 *   bad_dequeue   a task dequeued from a run queue was not READY (a task would
 *                 be executing on two CPUs, or a blocked task was dispatched)
 *   dup_enqueue   the same task was queued twice
 *   stale_home    a queue entry outlived a migration (expected occasionally,
 *                 but it must be handled, never crash)
 *   wake_requeue  a wake found its target run queue full, so the wakeup could
 *                 not be placed (must be re-armed, never dropped)
 *   stall         a CPU's LAPIC tick counter did not advance across a report
 *                 interval (dead CPU, deadlock or lost timer)
 *
 * Real hardware cannot hot-plug a CPU here, so the lifecycle that is actually
 * supported is tested instead: every AP is started once and then must keep
 * making progress for the whole run.
 */

int task_smp_stress_start(void);

#endif /* QMJY_SCHED_STRESS_H */
