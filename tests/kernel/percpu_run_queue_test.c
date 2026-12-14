#include "sched/core/run_queue.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

#define WORKERS 2U
#define ITEMS_PER_WORKER 3000U
#define TOTAL_ITEMS (WORKERS * ITEMS_PER_WORKER)

static qm_sched_run_queue_t queues[WORKERS];
static atomic_uint seen[TOTAL_ITEMS];
static atomic_uint produced;
static atomic_uint consumed;

struct worker_arg {
    uint32_t id;
};

static void *producer(void *opaque)
{
    const struct worker_arg *arg = opaque;
    uint32_t i;
    for (i = 0U; i < ITEMS_PER_WORKER; ++i) {
        uint32_t id = arg->id * ITEMS_PER_WORKER + i;
        void *task = (void *)(uintptr_t)(id + 1U);
        qm_status_t status;
        do {
            status = qm_sched_run_queue_enqueue(&queues[arg->id], task);
            if (status == QM_ERR_NO_SPACE)
                sched_yield();
        } while (status == QM_ERR_NO_SPACE);
        assert(status == QM_OK);
        atomic_fetch_add_explicit(&produced, 1U, memory_order_release);
    }
    return NULL;
}

static void *consumer(void *opaque)
{
    const struct worker_arg *arg = opaque;
    while (atomic_load_explicit(&consumed, memory_order_acquire) <
           TOTAL_ITEMS) {
        void *task = NULL;
        qm_status_t status =
            qm_sched_run_queue_dequeue(&queues[arg->id], &task);
        if (status == QM_ERR_NOT_FOUND) {
            uint32_t other = (arg->id + 1U) % WORKERS;
            status = qm_sched_run_queue_steal(&queues[arg->id], &queues[other]);
            if (status == QM_ERR_NOT_FOUND || status == QM_ERR_NO_SPACE) {
                sched_yield();
                continue;
            }
            assert(status == QM_OK);
            if (status == QM_OK) {
                status = qm_sched_run_queue_dequeue(&queues[arg->id], &task);
                if (status == QM_ERR_NOT_FOUND) {
                    sched_yield();
                    continue;
                }
            }
        }
        assert(status == QM_OK && task != NULL);
        {
            uint32_t id = (uint32_t)(uintptr_t)task - 1U;
            assert(id < TOTAL_ITEMS);
            assert(atomic_fetch_add_explicit(&seen[id], 1U,
                                             memory_order_acq_rel) == 0U);
        }
        atomic_fetch_add_explicit(&consumed, 1U, memory_order_release);
    }
    return NULL;
}

static void test_queue_boundaries(void)
{
    qm_sched_run_queue_t queue;
    void *task = NULL;
    uint32_t i;

    qm_sched_run_queue_init(&queue);
    assert(qm_sched_run_queue_dequeue(&queue, &task) == QM_ERR_NOT_FOUND);
    assert(qm_sched_run_queue_enqueue(&queue, NULL) == QM_ERR_INVALID);
    for (i = 0U; i < QM_SCHED_RUN_QUEUE_CAPACITY; ++i)
        assert(qm_sched_run_queue_enqueue(
                   &queue, (void *)(uintptr_t)(i + 1U)) == QM_OK);
    assert(qm_sched_run_queue_enqueue(&queue, (void *)1U) == QM_ERR_EXISTS);
    assert(qm_sched_run_queue_enqueue(
               &queue, (void *)(uintptr_t)(QM_SCHED_RUN_QUEUE_CAPACITY + 1U))
           == QM_ERR_NO_SPACE);
    assert(qm_sched_run_queue_count(&queue) == QM_SCHED_RUN_QUEUE_CAPACITY);
    for (i = 0U; i < QM_SCHED_RUN_QUEUE_CAPACITY; ++i) {
        assert(qm_sched_run_queue_dequeue(&queue, &task) == QM_OK);
        assert((uintptr_t)task == (uintptr_t)(i + 1U));
    }
    for (i = 0U; i < 4U; ++i)
        assert(qm_sched_run_queue_enqueue(
                   &queue, (void *)(uintptr_t)(i + 1U)) == QM_OK);
    assert(qm_sched_run_queue_remove(
               &queue, (void *)2U) == QM_OK);
    assert(qm_sched_run_queue_remove(
               &queue, (void *)99U) == QM_ERR_NOT_FOUND);
    assert(qm_sched_run_queue_dequeue(&queue, &task) == QM_OK);
    assert((uintptr_t)task == 1U);
    assert(qm_sched_run_queue_dequeue(&queue, &task) == QM_OK);
    assert((uintptr_t)task == 3U);
}

int main(void)
{
    pthread_t producers[WORKERS];
    pthread_t consumers[WORKERS];
    struct worker_arg args[WORKERS];
    uint32_t i;

    test_queue_boundaries();
    atomic_init(&produced, 0U);
    atomic_init(&consumed, 0U);
    for (i = 0U; i < TOTAL_ITEMS; ++i)
        atomic_init(&seen[i], 0U);
    for (i = 0U; i < WORKERS; ++i) {
        qm_sched_run_queue_init(&queues[i]);
        args[i].id = i;
        assert(pthread_create(&consumers[i], NULL, consumer, &args[i]) == 0);
    }
    for (i = 0U; i < WORKERS; ++i)
        assert(pthread_create(&producers[i], NULL, producer, &args[i]) == 0);
    for (i = 0U; i < WORKERS; ++i)
        assert(pthread_join(producers[i], NULL) == 0);
    for (i = 0U; i < WORKERS; ++i)
        assert(pthread_join(consumers[i], NULL) == 0);
    assert(atomic_load_explicit(&consumed, memory_order_acquire) ==
           TOTAL_ITEMS);
    for (i = 0U; i < TOTAL_ITEMS; ++i)
        assert(atomic_load_explicit(&seen[i], memory_order_acquire) == 1U);
    assert(qm_sched_run_queue_count(&queues[0]) == 0U);
    assert(qm_sched_run_queue_count(&queues[1]) == 0U);

    puts("Per-CPU run queue bounds, stealing and concurrent stress: PASS");
    return 0;
}
