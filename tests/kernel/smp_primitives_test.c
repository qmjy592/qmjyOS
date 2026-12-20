#include "qmjy/smp.h"
#include "qmjy/spinlock.h"

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#define THREAD_COUNT 4U
#define ITERATIONS 50000U

static qm_spinlock_t counter_lock = QM_SPINLOCK_INITIALIZER;
static uint64_t protected_counter;

struct worker_args {
    uint32_t iterations;
};

static void *counter_worker(void *opaque)
{
    const struct worker_args *args = (const struct worker_args *)opaque;
    uint32_t i;

    for (i = 0; i < args->iterations; ++i) {
        uintptr_t flags = qm_spin_lock_irqsave(&counter_lock);
        ++protected_counter;
        qm_spin_unlock_irqrestore(&counter_lock, flags);
    }
    return NULL;
}

int main(void)
{
    qm_smp_cpu_local_t *cpu0;
    qm_smp_cpu_local_t *cpu1;
    pthread_t threads[THREAD_COUNT];
    struct worker_args args = { ITERATIONS };
    uint32_t i;
    int task_token = 7;

    qm_smp_cpu_local_reset();
    assert(qm_smp_cpu_local_online_count() == 0U);
    assert(qm_smp_cpu_local_set_online(2U, 1) == QM_ERR_STATE);
    assert(qm_smp_cpu_local_register(0U, 0x10U, 1,
                                    0x1000U, 0x2000U) == QM_OK);
    assert(qm_smp_cpu_local_online_count() == 1U);
    assert(qm_smp_cpu_local_register(1U, 0x11U, 0,
                                    0x3000U, 0x4000U) == QM_OK);
    assert(qm_smp_cpu_local_online_count() == 1U);
    assert(qm_smp_cpu_local_set_online(1U, 1) == QM_OK);
    assert(qm_smp_cpu_local_online_count() == 2U);
    assert(qm_smp_cpu_local_set_online(1U, 1) == QM_OK);
    assert(qm_smp_cpu_local_online_count() == 2U);
    assert(qm_smp_cpu_local_set_online(1U, 0) == QM_OK);
    assert(qm_smp_cpu_local_online_count() == 1U);
    assert(qm_smp_cpu_local_note_ipi(1U) == QM_ERR_STATE);
    assert(qm_smp_cpu_local_lapic_timer_eoi(1U) == QM_ERR_STATE);
    assert(qm_smp_cpu_local_queue_test_ipi(1U, 0x10U) == QM_ERR_STATE);
    assert(qm_smp_cpu_local_register(1U, 0x11U, 1,
                                    0x3000U, 0x4000U) == QM_OK);
    assert(qm_smp_cpu_local_online_count() == 2U);
    assert(qm_smp_cpu_local_register(2U, 0x11U, 1,
                                    0x5000U, 0x6000U) == QM_ERR_EXISTS);
    assert(qm_smp_cpu_local_register(2U, 0x12U, 1,
                                    0x5001U, 0x6000U) == QM_ERR_INVALID);

    cpu0 = qm_smp_cpu_local_by_index(0U);
    cpu1 = qm_smp_cpu_local_by_apic_id(0x11U);
    assert(cpu0 != NULL && cpu1 != NULL);
    assert(cpu0->logical_id == 0U && cpu0->apic_id == 0x10U);
    assert(cpu1->logical_id == 1U && cpu1->apic_id == 0x11U);
    assert(__atomic_load_n(&cpu1->online, __ATOMIC_ACQUIRE) == 1U);
    assert(qm_smp_cpu_local_set_task(1U, &task_token) == QM_OK);
    assert(__atomic_load_n(&cpu1->current_task, __ATOMIC_ACQUIRE) ==
           (void *)&task_token);
    assert(qm_smp_cpu_local_tick(1U) == QM_OK);
    assert(__atomic_load_n(&cpu1->timer_ticks, __ATOMIC_RELAXED) == 1U);
    assert(qm_smp_cpu_local_tick(3U) == QM_ERR_STATE);
    {
        uint64_t ticks = 0U;
        assert(qm_smp_cpu_local_get_ticks(1U, &ticks) == QM_OK);
        assert(ticks == 1U);
        assert(qm_smp_cpu_local_get_ticks(3U, &ticks) == QM_ERR_NOT_FOUND);
        assert(qm_smp_cpu_local_get_ticks(1U, NULL) == QM_ERR_INVALID);
    }
    assert(qm_smp_cpu_local_lapic_timer_eoi(1U) == QM_OK);
    {
        uint64_t eoi_count = 0U;
        uint64_t received = 0U;
        uint64_t ipi_eoi = 0U;
        qm_status_t send_status = QM_OK;
        uint32_t target_apic_id = UINT32_MAX;

        assert(qm_smp_cpu_local_get_lapic_timer_eoi(1U, &eoi_count) ==
               QM_OK);
        assert(eoi_count == 1U);
        assert(qm_smp_cpu_local_get_lapic_timer_eoi(0U, &eoi_count) ==
               QM_OK);
        assert(eoi_count == 0U);
        assert(qm_smp_cpu_local_note_ipi(1U) == QM_OK);
        assert(qm_smp_cpu_local_note_ipi_eoi(1U) == QM_OK);
        assert(qm_smp_cpu_local_get_ipi_counts(1U, &received, &ipi_eoi) ==
               QM_OK);
        assert(received == 1U && ipi_eoi == 1U);
        assert(qm_smp_cpu_local_get_ipi_counts(0U, &received, &ipi_eoi) ==
               QM_OK);
        assert(received == 0U && ipi_eoi == 0U);

        assert(qm_smp_cpu_local_queue_test_ipi(1U, 0x10U) == QM_OK);
        assert(qm_smp_cpu_local_queue_test_ipi(1U, 0x11U) == QM_ERR_BUSY);
        assert(qm_smp_cpu_local_take_test_ipi(1U, &target_apic_id) == QM_OK);
        assert(target_apic_id == 0x10U);
        assert(qm_smp_cpu_local_queue_test_ipi(1U, 0x12U) == QM_ERR_BUSY);
        assert(qm_smp_cpu_local_complete_test_ipi(1U, QM_ERR_TIMEOUT) ==
               QM_OK);
        assert(qm_smp_cpu_local_test_ipi_status(1U, &send_status) == QM_OK);
        assert(send_status == QM_ERR_TIMEOUT);
        assert(qm_smp_cpu_local_complete_test_ipi(1U, QM_OK) ==
               QM_ERR_STATE);
        assert(qm_smp_cpu_local_take_test_ipi(1U, &target_apic_id) ==
               QM_ERR_NOT_FOUND);
        assert(qm_smp_cpu_local_queue_test_ipi(1U, 0x100U) == QM_ERR_RANGE);
        assert(qm_smp_cpu_local_take_test_ipi(1U, NULL) == QM_ERR_INVALID);
    }
    assert(qm_smp_cpu_local_request_reschedule(1U) == QM_OK);
    assert(__atomic_load_n(&cpu1->reschedule_pending,
                           __ATOMIC_ACQUIRE) == 1U);
    assert(qm_smp_cpu_local_consume_reschedule(1U) == QM_OK);
    assert(qm_smp_cpu_local_consume_reschedule(1U) == QM_ERR_NOT_FOUND);
    assert(qm_smp_cpu_local_add_runnable(1U) == QM_OK);
    assert(qm_smp_cpu_local_add_runnable(1U) == QM_OK);
    assert(qm_smp_cpu_local_remove_runnable(1U) == QM_OK);
    assert(__atomic_load_n(&cpu1->runnable_count,
                           __ATOMIC_ACQUIRE) == 1U);
    assert(qm_smp_cpu_local_remove_runnable(1U) == QM_OK);
    assert(qm_smp_cpu_local_remove_runnable(1U) == QM_ERR_NOT_FOUND);

    qm_spinlock_init(&counter_lock);
    assert(!qm_spin_is_locked(&counter_lock));
    assert(qm_spin_trylock(&counter_lock));
    assert(qm_spin_is_locked(&counter_lock));
    assert(!qm_spin_trylock(&counter_lock));
    qm_spin_unlock(&counter_lock);

    protected_counter = 0;
    for (i = 0; i < THREAD_COUNT; ++i)
        assert(pthread_create(&threads[i], NULL, counter_worker, &args) == 0);
    for (i = 0; i < THREAD_COUNT; ++i)
        assert(pthread_join(threads[i], NULL) == 0);
    assert(protected_counter ==
           (uint64_t)THREAD_COUNT * (uint64_t)ITERATIONS);

    puts("SMP per-CPU registry and concurrent spinlock tests: PASS");
    return 0;
}
