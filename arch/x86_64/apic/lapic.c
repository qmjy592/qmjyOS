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

qm_status_t qm_lapic_init(qm_lapic_t *lapic, const qm_lapic_ops_t *ops,
                          void *context, uint64_t physical_base,
                          uint8_t spurious_vector)
{
    uint64_t apic_msr;
    uint64_t requested_base;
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

    requested_base = apic_msr & QM_LAPIC_MSR_ADDRESS_MASK;
    if (requested_base != 0U && requested_base != physical_base)
        return QM_ERR_DEVICE;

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

qm_status_t qm_lapic_eoi(qm_lapic_t *lapic)
{
    if (lapic == NULL || !lapic->initialized)
        return QM_ERR_STATE;
    mmio_write(lapic, QM_LAPIC_REG_EOI, 0U);
    return QM_OK;
}

qm_status_t qm_lapic_set_task_priority(qm_lapic_t *lapic, uint8_t priority)
{
    if (lapic == NULL || !lapic->initialized)
        return QM_ERR_STATE;
    mmio_write(lapic, QM_LAPIC_REG_TPR, priority);
    return QM_OK;
}

qm_status_t qm_lapic_send_ipi(qm_lapic_t *lapic, uint8_t destination_apic_id,
                              uint8_t vector, uint8_t delivery_mode,
                              uint32_t poll_limit)
{
    uint32_t i;
    uint32_t low;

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
        delivery_mode == QM_LAPIC_IPI_LOWEST_PRIORITY ||
        delivery_mode == QM_LAPIC_IPI_NMI) {
        if (vector < 0x20U)
            return QM_ERR_RANGE;
    } else if (delivery_mode == QM_LAPIC_IPI_INIT && vector != 0U)
        return QM_ERR_RANGE;

    for (i = 0U; i < poll_limit; ++i) {
        if ((mmio_read(lapic, QM_LAPIC_REG_ICR_LOW) &
             QM_LAPIC_ICR_DELIVERY_PENDING) == 0U)
            break;
        lapic_cpu_relax();
    }
    if (i == poll_limit)
        return QM_ERR_TIMEOUT;

    mmio_write(lapic, QM_LAPIC_REG_ICR_HIGH,
               (uint32_t)destination_apic_id << 24);
    low = (uint32_t)vector | ((uint32_t)delivery_mode << 8) | (1U << 14);
    mmio_write(lapic, QM_LAPIC_REG_ICR_LOW, low);

    for (i = 0U; i < poll_limit; ++i) {
        if ((mmio_read(lapic, QM_LAPIC_REG_ICR_LOW) &
             QM_LAPIC_ICR_DELIVERY_PENDING) == 0U)
            return QM_OK;
        lapic_cpu_relax();
    }
    return QM_ERR_TIMEOUT;
}

uint32_t qm_lapic_current_id(const qm_lapic_t *lapic)
{
    return lapic != NULL && lapic->initialized ? lapic->apic_id : UINT32_MAX;
}
