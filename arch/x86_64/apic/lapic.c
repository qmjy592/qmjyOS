#include "lapic.h"

#include <stddef.h>

static uint32_t mmio_read(const qm_lapic_t *lapic, uint32_t offset)
{
    return lapic->registers[offset / sizeof(uint32_t)];
}

static void lapic_mmio_write_barrier(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile("mfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static void lapic_cpu_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#else
    __asm__ volatile("" ::: "memory");
#endif
}

static void mmio_write(qm_lapic_t *lapic, uint32_t offset, uint32_t value)
{
    lapic->registers[offset / sizeof(uint32_t)] = value;
    lapic_mmio_write_barrier();
}

static qm_status_t wait_for_icr_idle(qm_lapic_t *lapic, uint32_t poll_limit)
{
    uint32_t i;

    for (i = 0U; i < poll_limit; ++i) {
        if ((mmio_read(lapic, QM_LAPIC_REG_ICR_LOW) &
             QM_LAPIC_ICR_DELIVERY_PENDING) == 0U)
            return QM_OK;
        lapic_cpu_relax();
    }
    return QM_ERR_TIMEOUT;
}

static qm_status_t send_ipi_low(qm_lapic_t *lapic, uint8_t destination_apic_id,
                                uint32_t low, uint32_t poll_limit)
{
    qm_status_t status = wait_for_icr_idle(lapic, poll_limit);
    uint32_t i;

    if (status != QM_OK)
        return status;

    mmio_write(lapic, QM_LAPIC_REG_ICR_HIGH,
               (uint32_t)destination_apic_id << 24);
    mmio_write(lapic, QM_LAPIC_REG_ICR_LOW, low);

    for (i = 0U; i < poll_limit; ++i) {
        if ((mmio_read(lapic, QM_LAPIC_REG_ICR_LOW) &
             QM_LAPIC_ICR_DELIVERY_PENDING) == 0U)
            return QM_OK;
        lapic_cpu_relax();
    }
    return QM_ERR_TIMEOUT;
}

qm_status_t qm_lapic_init(qm_lapic_t *lapic, const qm_lapic_ops_t *ops,
                          void *context, uint64_t physical_base,
                          uint8_t spurious_vector)
{
    uint64_t apic_msr;
    volatile uint32_t *mapping = NULL;
    qm_status_t status;
    uint32_t svr;

    if (lapic == NULL || ops == NULL || ops->read_msr == NULL ||
        ops->write_msr == NULL || ops->map_mmio == NULL)
        return QM_ERR_INVALID;
    if (spurious_vector < 0x10U)
        return QM_ERR_RANGE;
    if (physical_base == 0U || (physical_base & 0xFFFU) != 0U)
        return QM_ERR_ALIGNMENT;
    if ((physical_base & ~QM_LAPIC_MSR_ADDRESS_MASK) != 0U)
        return QM_ERR_RANGE;

    lapic->registers = NULL;
    lapic->physical_base = 0U;
    lapic->apic_id = 0U;
    lapic->version = 0U;
    lapic->initialized = 0U;

    status = ops->read_msr(context, QM_LAPIC_MSR_BASE, &apic_msr);
    if (status != QM_OK)
        return status;
    if ((apic_msr & QM_LAPIC_MSR_X2APIC) != 0U)
        return QM_ERR_NOT_SUPPORTED;

    status = ops->map_mmio(context, physical_base, QM_LAPIC_MMIO_SIZE,
                           &mapping);
    if (status != QM_OK)
        return status;
    if (mapping == NULL)
        return QM_ERR_IO;

    apic_msr = (apic_msr & ~QM_LAPIC_MSR_ADDRESS_MASK) |
               (physical_base & QM_LAPIC_MSR_ADDRESS_MASK) |
               QM_LAPIC_MSR_ENABLE;
    status = ops->write_msr(context, QM_LAPIC_MSR_BASE, apic_msr);
    if (status != QM_OK)
        return status;

    lapic->registers = mapping;
    lapic->physical_base = physical_base;
    lapic->apic_id = mmio_read(lapic, QM_LAPIC_REG_ID) >> 24;
    lapic->version = mmio_read(lapic, QM_LAPIC_REG_VERSION);
    if ((lapic->version & 0xFFU) == 0U) {
        lapic->registers = NULL;
        return QM_ERR_DEVICE;
    }

    mmio_write(lapic, QM_LAPIC_REG_TPR, 0U);
    svr = mmio_read(lapic, QM_LAPIC_REG_SVR);
    svr = (svr & ~0xFFU) | (uint32_t)spurious_vector | QM_LAPIC_SVR_ENABLE;
    mmio_write(lapic, QM_LAPIC_REG_SVR, svr);
    lapic->initialized = 1U;
    return QM_OK;
}

qm_status_t qm_lapic_init_current_cpu(qm_lapic_t *lapic,
                                      volatile uint32_t *registers,
                                      uint64_t physical_base,
                                      uint8_t spurious_vector)
{
#if defined(__x86_64__)
    uint32_t low;
    uint32_t high;
    uint64_t apic_msr;
    uint32_t svr;

    if (lapic == NULL || registers == NULL || physical_base == 0U ||
        (physical_base & 0xFFFU) != 0U ||
        (physical_base & ~QM_LAPIC_MSR_ADDRESS_MASK) != 0U ||
        spurious_vector < 0x10U)
        return QM_ERR_INVALID;

    lapic->registers = NULL;
    lapic->physical_base = 0U;
    lapic->apic_id = 0U;
    lapic->version = 0U;
    lapic->initialized = 0U;

    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high)
                     : "c"(QM_LAPIC_MSR_BASE));
    apic_msr = ((uint64_t)high << 32) | low;
    if ((apic_msr & QM_LAPIC_MSR_X2APIC) != 0U)
        return QM_ERR_NOT_SUPPORTED;

    apic_msr = (apic_msr & ~QM_LAPIC_MSR_ADDRESS_MASK) |
               (physical_base & QM_LAPIC_MSR_ADDRESS_MASK) |
               QM_LAPIC_MSR_ENABLE;
    __asm__ volatile("wrmsr" ::
                     "c"(QM_LAPIC_MSR_BASE),
                     "a"((uint32_t)apic_msr),
                     "d"((uint32_t)(apic_msr >> 32)));

    lapic->registers = registers;
    lapic->physical_base = physical_base;
    lapic->apic_id = mmio_read(lapic, QM_LAPIC_REG_ID) >> 24;
    lapic->version = mmio_read(lapic, QM_LAPIC_REG_VERSION);
    if ((lapic->version & 0xFFU) == 0U) {
        lapic->registers = NULL;
        return QM_ERR_DEVICE;
    }
    mmio_write(lapic, QM_LAPIC_REG_TPR, 0U);
    svr = mmio_read(lapic, QM_LAPIC_REG_SVR);
    svr = (svr & ~0xFFU) | (uint32_t)spurious_vector | QM_LAPIC_SVR_ENABLE;
    mmio_write(lapic, QM_LAPIC_REG_SVR, svr);
    lapic->initialized = 1U;
    return QM_OK;
#else
    (void)lapic;
    (void)registers;
    (void)physical_base;
    (void)spurious_vector;
    return QM_ERR_NOT_SUPPORTED;
#endif
}

qm_status_t qm_lapic_eoi(qm_lapic_t *lapic)
{
    if (lapic == NULL || !lapic->initialized)
        return QM_ERR_STATE;
    mmio_write(lapic, QM_LAPIC_REG_EOI, 0U);
    return QM_OK;
}

qm_status_t qm_lapic_eoi_current_cpu(void)
{
#if defined(__x86_64__)
    volatile uint32_t *registers =
        (volatile uint32_t *)(uintptr_t)QM_LAPIC_MMIO_VIRTUAL_BASE;
    registers[QM_LAPIC_REG_EOI / sizeof(uint32_t)] = 0U;
    lapic_mmio_write_barrier();
    return QM_OK;
#else
    return QM_ERR_NOT_SUPPORTED;
#endif
}

qm_status_t qm_lapic_set_task_priority(qm_lapic_t *lapic, uint8_t priority)
{
    if (lapic == NULL || !lapic->initialized)
        return QM_ERR_STATE;
    mmio_write(lapic, QM_LAPIC_REG_TPR, priority);
    return QM_OK;
}

qm_status_t qm_lapic_timer_start_periodic(qm_lapic_t *lapic, uint8_t vector,
                                          uint32_t initial_count)
{
    uint32_t lvt;

    if (lapic == NULL || !lapic->initialized)
        return QM_ERR_STATE;
    if (vector < 0x10U || initial_count == 0U)
        return QM_ERR_RANGE;

    lvt = (uint32_t)vector | QM_LAPIC_TIMER_PERIODIC |
          QM_LAPIC_TIMER_MASKED;
    mmio_write(lapic, QM_LAPIC_REG_LVT_TIMER, lvt);
    mmio_write(lapic, QM_LAPIC_REG_TIMER_DIVIDE,
               QM_LAPIC_TIMER_DIVIDE_BY_16);
    mmio_write(lapic, QM_LAPIC_REG_TIMER_INITIAL, initial_count);
    mmio_write(lapic, QM_LAPIC_REG_LVT_TIMER,
               lvt & ~QM_LAPIC_TIMER_MASKED);
    return QM_OK;
}

qm_status_t qm_lapic_send_ipi(qm_lapic_t *lapic, uint8_t destination_apic_id,
                              uint8_t vector, uint8_t delivery_mode,
                              uint32_t poll_limit)
{
    uint32_t low;
    qm_status_t status;

    if (lapic == NULL || !lapic->initialized)
        return QM_ERR_STATE;
    if (poll_limit == 0U)
        return QM_ERR_RANGE;
    if (delivery_mode != QM_LAPIC_IPI_FIXED &&
        delivery_mode != QM_LAPIC_IPI_LOWEST_PRIORITY &&
        delivery_mode != QM_LAPIC_IPI_NMI &&
        delivery_mode != QM_LAPIC_IPI_INIT &&
        delivery_mode != QM_LAPIC_IPI_STARTUP)
        return QM_ERR_NOT_SUPPORTED;
    if (delivery_mode == QM_LAPIC_IPI_FIXED ||
        delivery_mode == QM_LAPIC_IPI_LOWEST_PRIORITY) {
        if (vector < 0x10U)
            return QM_ERR_RANGE;
    } else if ((delivery_mode == QM_LAPIC_IPI_INIT ||
                delivery_mode == QM_LAPIC_IPI_NMI) && vector != 0U)
        return QM_ERR_RANGE;
    else if (delivery_mode == QM_LAPIC_IPI_STARTUP && vector == 0U)
        return QM_ERR_RANGE;

    low = (uint32_t)vector | ((uint32_t)delivery_mode << 8);
    if (delivery_mode == QM_LAPIC_IPI_INIT)
        low |= QM_LAPIC_ICR_LEVEL_ASSERT | QM_LAPIC_ICR_TRIGGER_LEVEL;
    status = send_ipi_low(lapic, destination_apic_id, low, poll_limit);
    return status;
}

qm_status_t qm_lapic_send_init_deassert(qm_lapic_t *lapic,
                                        uint8_t destination_apic_id,
                                        uint32_t poll_limit)
{
    if (lapic == NULL || !lapic->initialized)
        return QM_ERR_STATE;
    if (poll_limit == 0U)
        return QM_ERR_RANGE;
    return send_ipi_low(lapic, destination_apic_id,
                        ((uint32_t)QM_LAPIC_IPI_INIT << 8) |
                            QM_LAPIC_ICR_TRIGGER_LEVEL,
                        poll_limit);
}

uint32_t qm_lapic_current_id(const qm_lapic_t *lapic)
{
    return lapic != NULL && lapic->initialized ? lapic->apic_id : UINT32_MAX;
}
