#include "arch/x86_64/apic/lapic.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct fake_hw {
    uint64_t apic_msr;
    uint64_t map_physical;
    volatile uint32_t regs[QM_LAPIC_MMIO_SIZE / sizeof(uint32_t)];
    uint32_t writes;
    int map_fail;
    int msr_fail;
};

static qm_status_t fake_read_msr(void *opaque, uint32_t msr, uint64_t *value)
{
    struct fake_hw *hw = opaque;
    if (msr != QM_LAPIC_MSR_BASE || value == NULL)
        return QM_ERR_INVALID;
    if (hw->msr_fail)
        return QM_ERR_IO;
    *value = hw->apic_msr;
    return QM_OK;
}

static qm_status_t fake_write_msr(void *opaque, uint32_t msr, uint64_t value)
{
    struct fake_hw *hw = opaque;
    if (msr != QM_LAPIC_MSR_BASE)
        return QM_ERR_INVALID;
    hw->apic_msr = value;
    ++hw->writes;
    return QM_OK;
}

static qm_status_t fake_map(void *opaque, uint64_t physical, size_t size,
                            volatile uint32_t **mapping)
{
    struct fake_hw *hw = opaque;
    if (physical != hw->map_physical ||
        size != QM_LAPIC_MMIO_SIZE || mapping == NULL)
        return QM_ERR_INVALID;
    if (hw->map_fail)
        return QM_ERR_IO;
    *mapping = hw->regs;
    return QM_OK;
}

int main(void)
{
    struct fake_hw hw;
    qm_lapic_t lapic;
    const qm_lapic_ops_t ops = { fake_read_msr, fake_write_msr, fake_map };

    memset(&hw, 0, sizeof(hw));
    memset(&lapic, 0, sizeof(lapic));
    hw.apic_msr = QM_LAPIC_DEFAULT_PHYSICAL_BASE;
    hw.map_physical = QM_LAPIC_DEFAULT_PHYSICAL_BASE;
    hw.regs[QM_LAPIC_REG_ID / 4U] = 0x2A000000U;
    hw.regs[QM_LAPIC_REG_VERSION / 4U] = 0x14U;

    assert(qm_lapic_eoi(&lapic) == QM_ERR_STATE);
    assert(qm_lapic_init(&lapic, &ops, &hw,
                         QM_LAPIC_DEFAULT_PHYSICAL_BASE, 0xFFU) == QM_OK);
    assert(lapic.initialized == 1U);
    assert(qm_lapic_current_id(&lapic) == 0x2AU);
    assert((hw.apic_msr & QM_LAPIC_MSR_ENABLE) != 0U);
    assert((hw.regs[QM_LAPIC_REG_SVR / 4U] & QM_LAPIC_SVR_ENABLE) != 0U);
    assert((hw.regs[QM_LAPIC_REG_SVR / 4U] & 0xFFU) == 0xFFU);

    hw.map_physical = 0xFEC00000ULL;
    assert(qm_lapic_init(&lapic, &ops, &hw,
                         hw.map_physical, 0xFFU) == QM_OK);
    assert((hw.apic_msr & QM_LAPIC_MSR_ADDRESS_MASK) == hw.map_physical);

    assert(qm_lapic_set_task_priority(&lapic, 0x20U) == QM_OK);
    assert(hw.regs[QM_LAPIC_REG_TPR / 4U] == 0x20U);
    assert(qm_lapic_timer_start_periodic(&lapic, QM_LAPIC_TIMER_VECTOR,
                                         0U) == QM_ERR_RANGE);
    assert(qm_lapic_timer_start_periodic(&lapic, 0x0FU,
                                         1000U) == QM_ERR_RANGE);
    assert(qm_lapic_timer_start_periodic(&lapic, QM_LAPIC_TIMER_VECTOR,
                                         1000000U) == QM_OK);
    assert(hw.regs[QM_LAPIC_REG_TIMER_DIVIDE / 4U] ==
           QM_LAPIC_TIMER_DIVIDE_BY_16);
    assert(hw.regs[QM_LAPIC_REG_TIMER_INITIAL / 4U] == 1000000U);
    assert(hw.regs[QM_LAPIC_REG_LVT_TIMER / 4U] ==
           (QM_LAPIC_TIMER_VECTOR | QM_LAPIC_TIMER_PERIODIC));
    assert(qm_lapic_eoi(&lapic) == QM_OK);
    assert(hw.regs[QM_LAPIC_REG_EOI / 4U] == 0U);
    assert(qm_lapic_send_ipi(&lapic, 0x31U, 0x40U,
                             QM_LAPIC_IPI_FIXED, 16U) == QM_OK);
    assert(hw.regs[QM_LAPIC_REG_ICR_HIGH / 4U] == 0x31000000U);
    assert((hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] & 0xFFU) == 0x40U);
    assert(qm_lapic_send_ipi(&lapic, 0x31U,
                             QM_LAPIC_SMP_TEST_VECTOR,
                             QM_LAPIC_IPI_FIXED, 16U) == QM_OK);
    assert((hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] & 0xFFU) ==
           QM_LAPIC_SMP_TEST_VECTOR);
    assert(qm_lapic_send_ipi(&lapic, 0x31U, 0x0FU,
                             QM_LAPIC_IPI_FIXED, 16U) == QM_ERR_RANGE);
    assert(qm_lapic_send_ipi(&lapic, 0x31U, 0U,
                             QM_LAPIC_IPI_INIT, 16U) == QM_OK);
    assert(((hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] >> 8) & 7U) ==
           QM_LAPIC_IPI_INIT);
    assert((hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] &
            (QM_LAPIC_ICR_LEVEL_ASSERT | QM_LAPIC_ICR_TRIGGER_LEVEL)) ==
           (QM_LAPIC_ICR_LEVEL_ASSERT | QM_LAPIC_ICR_TRIGGER_LEVEL));
    assert(qm_lapic_send_init_deassert(&lapic, 0x31U, 16U) == QM_OK);
    assert((hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] &
            (QM_LAPIC_ICR_LEVEL_ASSERT | QM_LAPIC_ICR_TRIGGER_LEVEL)) ==
           QM_LAPIC_ICR_TRIGGER_LEVEL);
    assert(qm_lapic_send_ipi(&lapic, 0x31U, 0x08U,
                             QM_LAPIC_IPI_STARTUP, 16U) == QM_OK);
    assert((hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] & 0xFFU) == 0x08U);
    assert((hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] &
            (QM_LAPIC_ICR_LEVEL_ASSERT | QM_LAPIC_ICR_TRIGGER_LEVEL)) == 0U);
    assert(qm_lapic_send_ipi(&lapic, 0x31U, 0U,
                             QM_LAPIC_IPI_NMI, 16U) == QM_OK);
    assert((hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] &
            (QM_LAPIC_ICR_LEVEL_ASSERT | QM_LAPIC_ICR_TRIGGER_LEVEL)) == 0U);
    hw.regs[QM_LAPIC_REG_ICR_LOW / 4U] = QM_LAPIC_ICR_DELIVERY_PENDING;
    assert(qm_lapic_send_ipi(&lapic, 0x31U, 0x40U,
                             QM_LAPIC_IPI_FIXED, 2U) == QM_ERR_TIMEOUT);
    assert(hw.regs[QM_LAPIC_REG_ICR_HIGH / 4U] == 0x31000000U);
    assert(qm_lapic_send_ipi(&lapic, 0x31U, 0U,
                             QM_LAPIC_IPI_STARTUP, 16U) == QM_ERR_RANGE);
    assert(qm_lapic_send_init_deassert(&lapic, 0x31U, 0U) == QM_ERR_RANGE);

    memset(&lapic, 0, sizeof(lapic));
    hw.apic_msr |= QM_LAPIC_MSR_X2APIC;
    assert(qm_lapic_init(&lapic, &ops, &hw,
                         QM_LAPIC_DEFAULT_PHYSICAL_BASE, 0xFFU) ==
           QM_ERR_NOT_SUPPORTED);
    hw.apic_msr &= ~QM_LAPIC_MSR_X2APIC;
    hw.map_physical = QM_LAPIC_DEFAULT_PHYSICAL_BASE;
    hw.map_fail = 1;
    assert(qm_lapic_init(&lapic, &ops, &hw,
                         QM_LAPIC_DEFAULT_PHYSICAL_BASE, 0xFFU) == QM_ERR_IO);
    assert(qm_lapic_init(&lapic, &ops, &hw,
                         QM_LAPIC_DEFAULT_PHYSICAL_BASE + 1U, 0xFFU) ==
           QM_ERR_ALIGNMENT);
    assert(qm_lapic_init(&lapic, &ops, &hw,
                         0x1000000000ULL, 0xFFU) == QM_ERR_RANGE);

    puts("Local APIC xAPIC register, MSR, EOI, IPI and failure-path tests: PASS");
    return 0;
}
