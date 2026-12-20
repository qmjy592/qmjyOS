#include "qmjy/smp.h"
#include "qmjy/spinlock.h"

#include <stddef.h>

static qm_smp_cpu_local_t g_cpu_local[QM_SMP_MAX_CPUS];
static qm_spinlock_t g_cpu_local_lock = QM_SPINLOCK_INITIALIZER;
static volatile uint32_t g_online_count;

void qm_smp_cpu_local_reset(void)
{
    uintptr_t flags = qm_spin_lock_irqsave(&g_cpu_local_lock);
    uint32_t i;

    for (i = 0; i < QM_SMP_MAX_CPUS; ++i) {
        g_cpu_local[i].logical_id = i;
        g_cpu_local[i].apic_id = 0;
        g_cpu_local[i].boot_stack_top = 0;
        g_cpu_local[i].interrupt_stack_top = 0;
        g_cpu_local[i].current_task = NULL;
        g_cpu_local[i].timer_ticks = 0;
        g_cpu_local[i].lapic_timer_eoi_count = 0;
        g_cpu_local[i].ipi_received = 0;
        g_cpu_local[i].ipi_eoi_count = 0;
        g_cpu_local[i].ipi_test_state = 0U;
        g_cpu_local[i].ipi_test_target_apic_id = 0U;
        g_cpu_local[i].ipi_test_send_status = QM_ERR_STATE;
        g_cpu_local[i].reschedule_pending = 0U;
        g_cpu_local[i].runnable_count = 0U;
        __atomic_store_n(&g_cpu_local[i].online, 0U, __ATOMIC_RELEASE);
        __atomic_store_n(&g_cpu_local[i].registered, 0U, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_online_count, 0U, __ATOMIC_RELEASE);
    qm_spin_unlock_irqrestore(&g_cpu_local_lock, flags);
}

qm_status_t qm_smp_cpu_local_register(uint32_t logical_id,
                                      uint32_t apic_id,
                                      int online,
                                      uint64_t boot_stack_top,
                                      uint64_t interrupt_stack_top)
{
    qm_smp_cpu_local_t *slot;
    uintptr_t flags;
    uint32_t i;
    uint32_t was_online;

    if (logical_id >= QM_SMP_MAX_CPUS || (online != 0 && online != 1))
        return QM_ERR_RANGE;
    if (online && (boot_stack_top == 0 || interrupt_stack_top == 0 ||
                   (boot_stack_top & 0xFULL) != 0 ||
                   (interrupt_stack_top & 0xFULL) != 0))
        return QM_ERR_INVALID;

    flags = qm_spin_lock_irqsave(&g_cpu_local_lock);
    slot = &g_cpu_local[logical_id];
    for (i = 0; i < QM_SMP_MAX_CPUS; ++i) {
        if (i != logical_id && g_cpu_local[i].registered &&
            g_cpu_local[i].apic_id == apic_id) {
            qm_spin_unlock_irqrestore(&g_cpu_local_lock, flags);
            return QM_ERR_EXISTS;
        }
    }

    was_online = __atomic_load_n(&slot->online, __ATOMIC_RELAXED);
    if (slot->registered && slot->apic_id != apic_id) {
        qm_spin_unlock_irqrestore(&g_cpu_local_lock, flags);
        return QM_ERR_BUSY;
    }

    slot->logical_id = logical_id;
    slot->apic_id = apic_id;
    slot->boot_stack_top = boot_stack_top;
    slot->interrupt_stack_top = interrupt_stack_top;
    __atomic_store_n(&slot->registered, 1U, __ATOMIC_RELEASE);
    __atomic_store_n(&slot->online, (uint32_t)online, __ATOMIC_RELEASE);
    if (was_online == 0U && online != 0)
        __atomic_add_fetch(&g_online_count, 1U, __ATOMIC_RELEASE);
    else if (was_online != 0U && online == 0)
        __atomic_sub_fetch(&g_online_count, 1U, __ATOMIC_RELEASE);

    qm_spin_unlock_irqrestore(&g_cpu_local_lock, flags);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_set_online(uint32_t logical_id, int online)
{
    qm_smp_cpu_local_t *slot;
    uintptr_t flags;
    uint32_t was_online;

    if (logical_id >= QM_SMP_MAX_CPUS || (online != 0 && online != 1))
        return QM_ERR_RANGE;

    flags = qm_spin_lock_irqsave(&g_cpu_local_lock);
    slot = &g_cpu_local[logical_id];
    if (!__atomic_load_n(&slot->registered, __ATOMIC_ACQUIRE)) {
        qm_spin_unlock_irqrestore(&g_cpu_local_lock, flags);
        return QM_ERR_STATE;
    }
    if (online && (slot->boot_stack_top == 0U ||
                   slot->interrupt_stack_top == 0U)) {
        qm_spin_unlock_irqrestore(&g_cpu_local_lock, flags);
        return QM_ERR_INVALID;
    }

    was_online = __atomic_load_n(&slot->online, __ATOMIC_RELAXED);
    if (was_online != (uint32_t)online) {
        __atomic_store_n(&slot->online, (uint32_t)online, __ATOMIC_RELEASE);
        if (online)
            __atomic_add_fetch(&g_online_count, 1U, __ATOMIC_RELEASE);
        else
            __atomic_sub_fetch(&g_online_count, 1U, __ATOMIC_RELEASE);
    }
    qm_spin_unlock_irqrestore(&g_cpu_local_lock, flags);
    return QM_OK;
}

qm_smp_cpu_local_t *qm_smp_cpu_local_by_index(uint32_t logical_id)
{
    if (logical_id >= QM_SMP_MAX_CPUS ||
        !__atomic_load_n(&g_cpu_local[logical_id].registered,
                         __ATOMIC_ACQUIRE))
        return NULL;
    return &g_cpu_local[logical_id];
}

qm_smp_cpu_local_t *qm_smp_cpu_local_by_apic_id(uint32_t apic_id)
{
    uint32_t i;
    for (i = 0; i < QM_SMP_MAX_CPUS; ++i) {
        if (__atomic_load_n(&g_cpu_local[i].registered, __ATOMIC_ACQUIRE) &&
            g_cpu_local[i].apic_id == apic_id)
            return &g_cpu_local[i];
    }
    return NULL;
}

uint32_t qm_smp_cpu_local_online_count(void)
{
    return __atomic_load_n(&g_online_count, __ATOMIC_ACQUIRE);
}

uint32_t qm_smp_apic_id_current(void)
{
#if defined(QM_SPINLOCK_HOST_TEST) && !defined(__x86_64__)
    /* Host-side primitive tests model a single CPU and need no APIC query. */
    return 0U;
#elif defined(__x86_64__)
    uint32_t max_leaf;
    uint32_t eax, ebx, ecx, edx;

    __asm__ volatile("cpuid"
        : "=a"(max_leaf), "=b"(ebx), "=c"(ecx), "=d"(edx)
        : "a"(0), "c"(0));
    if (max_leaf >= 0x0BU) {
        eax = 0x0BU;
        ecx = 0;
        __asm__ volatile("cpuid"
            : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
        if ((ebx & 0xFFFFU) != 0U)
            return edx;
    }

    eax = 1U;
    ecx = 0;
    __asm__ volatile("cpuid"
        : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    return (ebx >> 24) & 0xFFU;
#else
    /* This file is x86 SMP support; non-x86 host tests use CPU 0. */
    return 0U;
#endif
}

qm_smp_cpu_local_t *qm_smp_cpu_local_current(void)
{
    return qm_smp_cpu_local_by_apic_id(qm_smp_apic_id_current());
}

qm_status_t qm_smp_cpu_local_set_task(uint32_t logical_id, void *task)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(logical_id);
    if (cpu == NULL || !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    __atomic_store_n(&cpu->current_task, task, __ATOMIC_RELEASE);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_set_current_task(void *task)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_current();
    if (cpu == NULL || !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    __atomic_store_n(&cpu->current_task, task, __ATOMIC_RELEASE);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_tick(uint32_t logical_id)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(logical_id);
    if (cpu == NULL || !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    __atomic_add_fetch(&cpu->timer_ticks, 1U, __ATOMIC_RELAXED);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_get_ticks(uint32_t logical_id,
                                       uint64_t *ticks)
{
    qm_smp_cpu_local_t *cpu;

    if (ticks == NULL)
        return QM_ERR_INVALID;
    if (logical_id >= QM_SMP_MAX_CPUS)
        return QM_ERR_RANGE;
    cpu = qm_smp_cpu_local_by_index(logical_id);
    if (cpu == NULL)
        return QM_ERR_NOT_FOUND;
    *ticks = __atomic_load_n(&cpu->timer_ticks, __ATOMIC_ACQUIRE);
    return QM_OK;
}

static qm_status_t cpu_local_require_online(uint32_t logical_id,
                                            qm_smp_cpu_local_t **cpu)
{
    if (logical_id >= QM_SMP_MAX_CPUS)
        return QM_ERR_RANGE;
    *cpu = qm_smp_cpu_local_by_index(logical_id);
    if (*cpu == NULL ||
        !__atomic_load_n(&(*cpu)->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_lapic_timer_eoi(uint32_t logical_id)
{
    qm_smp_cpu_local_t *cpu;
    qm_status_t status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    __atomic_add_fetch(&cpu->lapic_timer_eoi_count, 1U, __ATOMIC_RELAXED);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_get_lapic_timer_eoi(uint32_t logical_id,
                                                 uint64_t *count)
{
    qm_smp_cpu_local_t *cpu;
    qm_status_t status;

    if (count == NULL)
        return QM_ERR_INVALID;
    status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    *count = __atomic_load_n(&cpu->lapic_timer_eoi_count, __ATOMIC_ACQUIRE);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_note_ipi(uint32_t logical_id)
{
    qm_smp_cpu_local_t *cpu;
    qm_status_t status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    __atomic_add_fetch(&cpu->ipi_received, 1U, __ATOMIC_RELAXED);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_note_ipi_eoi(uint32_t logical_id)
{
    qm_smp_cpu_local_t *cpu;
    qm_status_t status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    __atomic_add_fetch(&cpu->ipi_eoi_count, 1U, __ATOMIC_RELAXED);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_get_ipi_counts(uint32_t logical_id,
                                            uint64_t *received,
                                            uint64_t *eoi_count)
{
    qm_smp_cpu_local_t *cpu;
    qm_status_t status;

    if (received == NULL || eoi_count == NULL)
        return QM_ERR_INVALID;
    status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    *received = __atomic_load_n(&cpu->ipi_received, __ATOMIC_ACQUIRE);
    *eoi_count = __atomic_load_n(&cpu->ipi_eoi_count, __ATOMIC_ACQUIRE);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_queue_test_ipi(uint32_t logical_id,
                                            uint32_t target_apic_id)
{
    qm_smp_cpu_local_t *cpu;
    uint32_t expected = 0U;
    qm_status_t status;

    if (target_apic_id > UINT8_MAX)
        return QM_ERR_RANGE;
    status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    if (!__atomic_compare_exchange_n(&cpu->ipi_test_state, &expected, 2U, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return QM_ERR_BUSY;
    __atomic_store_n(&cpu->ipi_test_target_apic_id, target_apic_id,
                     __ATOMIC_RELAXED);
    __atomic_store_n(&cpu->ipi_test_send_status, QM_ERR_BUSY,
                     __ATOMIC_RELAXED);
    __atomic_store_n(&cpu->ipi_test_state, 1U, __ATOMIC_RELEASE);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_take_test_ipi(uint32_t logical_id,
                                           uint32_t *target_apic_id)
{
    qm_smp_cpu_local_t *cpu;
    uint32_t expected = 1U;
    qm_status_t status;

    if (target_apic_id == NULL)
        return QM_ERR_INVALID;
    status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    if (!__atomic_compare_exchange_n(&cpu->ipi_test_state, &expected, 2U, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return expected == 0U ? QM_ERR_NOT_FOUND : QM_ERR_BUSY;
    *target_apic_id =
        __atomic_load_n(&cpu->ipi_test_target_apic_id, __ATOMIC_RELAXED);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_complete_test_ipi(uint32_t logical_id,
                                               qm_status_t send_status)
{
    qm_smp_cpu_local_t *cpu;
    qm_status_t status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    if (__atomic_load_n(&cpu->ipi_test_state, __ATOMIC_ACQUIRE) != 2U)
        return QM_ERR_STATE;
    __atomic_store_n(&cpu->ipi_test_send_status, (int32_t)send_status,
                     __ATOMIC_RELAXED);
    __atomic_store_n(&cpu->ipi_test_state, 0U, __ATOMIC_RELEASE);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_test_ipi_status(uint32_t logical_id,
                                             qm_status_t *send_status)
{
    qm_smp_cpu_local_t *cpu;
    qm_status_t status;

    if (send_status == NULL)
        return QM_ERR_INVALID;
    status = cpu_local_require_online(logical_id, &cpu);
    if (status != QM_OK)
        return status;
    if (__atomic_load_n(&cpu->ipi_test_state, __ATOMIC_ACQUIRE) != 0U)
        return QM_ERR_BUSY;
    *send_status = (qm_status_t)__atomic_load_n(
        &cpu->ipi_test_send_status, __ATOMIC_ACQUIRE);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_request_reschedule(uint32_t logical_id)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(logical_id);
    if (cpu == NULL || !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    __atomic_store_n(&cpu->reschedule_pending, 1U, __ATOMIC_RELEASE);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_consume_reschedule(uint32_t logical_id)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(logical_id);
    if (cpu == NULL || !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    if (__atomic_exchange_n(&cpu->reschedule_pending, 0U,
                            __ATOMIC_ACQ_REL) == 0U)
        return QM_ERR_NOT_FOUND;
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_add_runnable(uint32_t logical_id)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(logical_id);
    if (cpu == NULL || !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    if (__atomic_load_n(&cpu->runnable_count, __ATOMIC_ACQUIRE) ==
        UINT32_MAX)
        return QM_ERR_OVERFLOW;
    __atomic_add_fetch(&cpu->runnable_count, 1U, __ATOMIC_ACQ_REL);
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_remove_runnable(uint32_t logical_id)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(logical_id);
    if (cpu == NULL || !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    if (__atomic_load_n(&cpu->runnable_count, __ATOMIC_ACQUIRE) == 0U)
        return QM_ERR_NOT_FOUND;
    __atomic_sub_fetch(&cpu->runnable_count, 1U, __ATOMIC_ACQ_REL);
    return QM_OK;
}
