#include "ioapic.h"

#include <stddef.h>

static void ioapic_fence(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile("mfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

qm_status_t qm_ioapic_mmio_read(void *context, uint8_t reg, uint32_t *value)
{
    volatile uint32_t *base = (volatile uint32_t *)context;
    if (base == NULL || value == NULL)
        return QM_ERR_INVALID;
    base[0] = reg;
    ioapic_fence();
    *value = base[4];
    ioapic_fence();
    return QM_OK;
}

qm_status_t qm_ioapic_mmio_write(void *context, uint8_t reg, uint32_t value)
{
    volatile uint32_t *base = (volatile uint32_t *)context;
    if (base == NULL)
        return QM_ERR_INVALID;
    base[0] = reg;
    ioapic_fence();
    base[4] = value;
    ioapic_fence();
    return QM_OK;
}

const qm_ioapic_ops_t qm_ioapic_mmio_ops = {
    qm_ioapic_mmio_read,
    qm_ioapic_mmio_write
};

qm_status_t qm_ioapic_init(qm_ioapic_t *ioapic,
                           const qm_ioapic_ops_t *ops, void *context,
                           uint32_t gsi_base)
{
    uint32_t id_reg;
    uint32_t version_reg;
    qm_status_t status;

    if (ioapic == NULL || ops == NULL || ops->read == NULL ||
        ops->write == NULL || context == NULL)
        return QM_ERR_INVALID;
    ioapic->initialized = 0U;
    ioapic->ops = *ops;
    ioapic->context = context;
    ioapic->gsi_base = gsi_base;
    ioapic->redirection_count = 0U;
    ioapic->id = 0U;
    ioapic->version = 0U;
    qm_spinlock_init(&ioapic->lock);

    status = ioapic->ops.read(ioapic->context, QM_IOAPIC_REG_ID, &id_reg);
    if (status != QM_OK)
        return status;
    status = ioapic->ops.read(ioapic->context, QM_IOAPIC_REG_VERSION,
                              &version_reg);
    if (status != QM_OK)
        return status;

    ioapic->id = (uint8_t)((id_reg >> 24) & 0x0FU);
    ioapic->version = (uint8_t)(version_reg & 0xFFU);
    ioapic->redirection_count = ((version_reg >> 16) & 0xFFU) + 1U;
    if (ioapic->version == 0U || ioapic->redirection_count == 0U ||
        ioapic->redirection_count > 120U ||
        gsi_base > UINT32_MAX - ioapic->redirection_count)
        return QM_ERR_DEVICE;
    ioapic->initialized = 1U;
    return QM_OK;
}

static qm_status_t gsi_to_index(const qm_ioapic_t *ioapic, uint32_t gsi,
                                uint32_t *index)
{
    if (gsi < ioapic->gsi_base ||
        gsi - ioapic->gsi_base >= ioapic->redirection_count)
        return QM_ERR_RANGE;
    *index = gsi - ioapic->gsi_base;
    return QM_OK;
}

qm_status_t qm_ioapic_route_gsi(qm_ioapic_t *ioapic, uint32_t gsi,
                                uint8_t vector, uint8_t destination_apic_id,
                                uint32_t flags)
{
    uint32_t index;
    uint32_t low_reg;
    uint32_t old_low;
    uint32_t low;
    uint32_t high;
    qm_status_t status;
    uintptr_t irq_flags;

    if (ioapic == NULL || !ioapic->initialized)
        return QM_ERR_STATE;
    if (vector < 0x20U || (flags & ~QM_IOAPIC_ROUTE_VALID_FLAGS) != 0U)
        return QM_ERR_RANGE;
    status = gsi_to_index(ioapic, gsi, &index);
    if (status != QM_OK)
        return status;
    low_reg = QM_IOAPIC_REG_REDIR_BASE + index * 2U;

    irq_flags = qm_spin_lock_irqsave(&ioapic->lock);
    status = ioapic->ops.read(ioapic->context, (uint8_t)low_reg, &old_low);
    if (status != QM_OK)
        goto out;

    /* Mask first, update destination, then publish the final low word. */
    status = ioapic->ops.write(ioapic->context, (uint8_t)low_reg,
                               old_low | QM_IOAPIC_REDIR_MASK);
    if (status != QM_OK)
        goto out;
    high = (uint32_t)destination_apic_id << 24;
    status = ioapic->ops.write(ioapic->context, (uint8_t)(low_reg + 1U), high);
    if (status != QM_OK)
        goto out;

    low = vector;
    if ((flags & QM_IOAPIC_ROUTE_ACTIVE_LOW) != 0U)
        low |= QM_IOAPIC_REDIR_ACTIVE_LOW;
    if ((flags & QM_IOAPIC_ROUTE_LEVEL) != 0U)
        low |= QM_IOAPIC_REDIR_LEVEL;
    if ((flags & QM_IOAPIC_ROUTE_MASKED) != 0U)
        low |= QM_IOAPIC_REDIR_MASK;
    status = ioapic->ops.write(ioapic->context, (uint8_t)low_reg, low);
out:
    qm_spin_unlock_irqrestore(&ioapic->lock, irq_flags);
    return status;
}

qm_status_t qm_ioapic_mask_gsi(qm_ioapic_t *ioapic, uint32_t gsi, int masked)
{
    uint32_t index;
    uint32_t low_reg;
    uint32_t low;
    qm_status_t status;
    uintptr_t irq_flags;

    if (ioapic == NULL || !ioapic->initialized)
        return QM_ERR_STATE;
    if (masked != 0 && masked != 1)
        return QM_ERR_INVALID;
    status = gsi_to_index(ioapic, gsi, &index);
    if (status != QM_OK)
        return status;
    low_reg = QM_IOAPIC_REG_REDIR_BASE + index * 2U;

    irq_flags = qm_spin_lock_irqsave(&ioapic->lock);
    status = ioapic->ops.read(ioapic->context, (uint8_t)low_reg, &low);
    if (status == QM_OK) {
        if (masked)
            low |= QM_IOAPIC_REDIR_MASK;
        else
            low &= ~QM_IOAPIC_REDIR_MASK;
        status = ioapic->ops.write(ioapic->context, (uint8_t)low_reg, low);
    }
    qm_spin_unlock_irqrestore(&ioapic->lock, irq_flags);
    return status;
}
