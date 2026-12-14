#include "run_queue.h"

#include <stddef.h>

static int queue_contains_locked(const qm_sched_run_queue_t *queue,
                                 const void *task)
{
    uint32_t i;
    for (i = 0U; i < queue->count; ++i) {
        uint32_t index = (queue->head + i) % QM_SCHED_RUN_QUEUE_CAPACITY;
        if (queue->tasks[index] == task)
            return 1;
    }
    return 0;
}

void qm_sched_run_queue_init(qm_sched_run_queue_t *queue)
{
    uint32_t i;
    if (queue == NULL)
        return;
    qm_spinlock_init(&queue->lock);
    queue->head = 0U;
    queue->count = 0U;
    for (i = 0U; i < QM_SCHED_RUN_QUEUE_CAPACITY; ++i)
        queue->tasks[i] = NULL;
}

qm_status_t qm_sched_run_queue_enqueue(qm_sched_run_queue_t *queue,
                                       void *task)
{
    uintptr_t flags;
    uint32_t tail;

    if (queue == NULL || task == NULL)
        return QM_ERR_INVALID;
    flags = qm_spin_lock_irqsave(&queue->lock);
    if (queue_contains_locked(queue, task)) {
        qm_spin_unlock_irqrestore(&queue->lock, flags);
        return QM_ERR_EXISTS;
    }
    if (queue->count == QM_SCHED_RUN_QUEUE_CAPACITY) {
        qm_spin_unlock_irqrestore(&queue->lock, flags);
        return QM_ERR_NO_SPACE;
    }
    tail = (queue->head + queue->count) % QM_SCHED_RUN_QUEUE_CAPACITY;
    queue->tasks[tail] = task;
    ++queue->count;
    qm_spin_unlock_irqrestore(&queue->lock, flags);
    return QM_OK;
}

qm_status_t qm_sched_run_queue_dequeue(qm_sched_run_queue_t *queue,
                                       void **out_task)
{
    uintptr_t flags;
    if (out_task != NULL)
        *out_task = NULL;
    if (queue == NULL || out_task == NULL)
        return QM_ERR_INVALID;
    flags = qm_spin_lock_irqsave(&queue->lock);
    if (queue->count == 0U) {
        qm_spin_unlock_irqrestore(&queue->lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    *out_task = queue->tasks[queue->head];
    queue->tasks[queue->head] = NULL;
    queue->head = (queue->head + 1U) % QM_SCHED_RUN_QUEUE_CAPACITY;
    --queue->count;
    qm_spin_unlock_irqrestore(&queue->lock, flags);
    return QM_OK;
}

qm_status_t qm_sched_run_queue_remove(qm_sched_run_queue_t *queue,
                                      void *task)
{
    uintptr_t flags;
    uint32_t i;
    uint32_t index;

    if (queue == NULL || task == NULL)
        return QM_ERR_INVALID;
    flags = qm_spin_lock_irqsave(&queue->lock);
    for (i = 0U; i < queue->count; ++i) {
        index = (queue->head + i) % QM_SCHED_RUN_QUEUE_CAPACITY;
        if (queue->tasks[index] == task) {
            uint32_t j;
            for (j = i; j + 1U < queue->count; ++j) {
                uint32_t from =
                    (queue->head + j + 1U) % QM_SCHED_RUN_QUEUE_CAPACITY;
                uint32_t to =
                    (queue->head + j) % QM_SCHED_RUN_QUEUE_CAPACITY;
                queue->tasks[to] = queue->tasks[from];
            }
            index = (queue->head + queue->count - 1U) %
                    QM_SCHED_RUN_QUEUE_CAPACITY;
            queue->tasks[index] = NULL;
            --queue->count;
            qm_spin_unlock_irqrestore(&queue->lock, flags);
            return QM_OK;
        }
    }
    qm_spin_unlock_irqrestore(&queue->lock, flags);
    return QM_ERR_NOT_FOUND;
}

qm_status_t qm_sched_run_queue_steal(qm_sched_run_queue_t *destination,
                                     qm_sched_run_queue_t *source)
{
    qm_sched_run_queue_t *first;
    qm_sched_run_queue_t *second;
    uintptr_t first_flags;
    uintptr_t second_flags;
    uint32_t tail;

    if (destination == NULL || source == NULL || destination == source)
        return QM_ERR_INVALID;

    first = (uintptr_t)destination < (uintptr_t)source ?
            destination : source;
    second = first == destination ? source : destination;
    first_flags = qm_spin_lock_irqsave(&first->lock);
    second_flags = qm_spin_lock_irqsave(&second->lock);
    if (source->count == 0U) {
        qm_spin_unlock_irqrestore(&second->lock, second_flags);
        qm_spin_unlock_irqrestore(&first->lock, first_flags);
        return QM_ERR_NOT_FOUND;
    }
    if (destination->count == QM_SCHED_RUN_QUEUE_CAPACITY) {
        qm_spin_unlock_irqrestore(&second->lock, second_flags);
        qm_spin_unlock_irqrestore(&first->lock, first_flags);
        return QM_ERR_NO_SPACE;
    }
    tail = (source->head + source->count - 1U) %
           QM_SCHED_RUN_QUEUE_CAPACITY;
    if (queue_contains_locked(destination, source->tasks[tail])) {
        qm_spin_unlock_irqrestore(&second->lock, second_flags);
        qm_spin_unlock_irqrestore(&first->lock, first_flags);
        return QM_ERR_EXISTS;
    }
    {
        void *task = source->tasks[tail];
        source->tasks[tail] = NULL;
        --source->count;
        tail = (destination->head + destination->count) %
               QM_SCHED_RUN_QUEUE_CAPACITY;
        destination->tasks[tail] = task;
    }
    ++destination->count;
    qm_spin_unlock_irqrestore(&second->lock, second_flags);
    qm_spin_unlock_irqrestore(&first->lock, first_flags);
    return QM_OK;
}

uint32_t qm_sched_run_queue_count(qm_sched_run_queue_t *queue)
{
    uintptr_t flags;
    uint32_t count;
    if (queue == NULL)
        return 0U;
    flags = qm_spin_lock_irqsave(&queue->lock);
    count = queue->count;
    qm_spin_unlock_irqrestore(&queue->lock, flags);
    return count;
}
