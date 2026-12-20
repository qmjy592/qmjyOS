#ifndef QMJY_SCHED_RUN_QUEUE_H
#define QMJY_SCHED_RUN_QUEUE_H

#include <stdint.h>
#include "qmjy/error.h"
#include "qmjy/spinlock.h"

#define QM_SCHED_RUN_QUEUE_CAPACITY 64U

typedef struct qm_sched_run_queue {
    qm_spinlock_t lock;
    void *tasks[QM_SCHED_RUN_QUEUE_CAPACITY];
    uint32_t head;
    uint32_t count;
} qm_sched_run_queue_t;

void qm_sched_run_queue_init(qm_sched_run_queue_t *queue);
qm_status_t qm_sched_run_queue_enqueue(qm_sched_run_queue_t *queue,
                                       void *task);
qm_status_t qm_sched_run_queue_dequeue(qm_sched_run_queue_t *queue,
                                       void **out_task);
qm_status_t qm_sched_run_queue_remove(qm_sched_run_queue_t *queue,
                                      void *task);
/* Atomically moves the newest source task to the destination queue. */
qm_status_t qm_sched_run_queue_steal(qm_sched_run_queue_t *destination,
                                     qm_sched_run_queue_t *source);
uint32_t qm_sched_run_queue_count(qm_sched_run_queue_t *queue);

#endif
