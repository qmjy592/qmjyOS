#include "qmjy/pci_mmio.h"

#include <stddef.h>

#define PCI_BAR_IO_SPACE 0x1U

static int pci_address_equal(const qm_pci_device_t *device,
                             const qm_pci_mmio_region_t *region)
{
    return device->address.bus == region->address_bus &&
        device->address.device == region->address_device &&
        device->address.function == region->address_function;
}

static qm_status_t pci_mmio_region_lookup_locked(qm_pci_mmio_t *mmio,
                                                 const qm_pci_device_t *device,
                                                 uint8_t bar_index,
                                                 uint32_t *out_index)
{
    uint32_t i;

    for (i = 0U; i < QM_PCI_MMIO_MAX_MAPPINGS; ++i) {
        const qm_pci_mmio_region_t *region = &mmio->regions[i];
        if (region->in_use != 0U &&
            region->bar_index == bar_index &&
            pci_address_equal(device, region)) {
            *out_index = i;
            return QM_OK;
        }
    }
    return QM_ERR_NOT_FOUND;
}

qm_status_t qm_pci_mmio_init(qm_pci_mmio_t *mmio,
                             const qm_pci_mmio_ops_t *ops,
                             void *context)
{
    uint32_t i;

    if (mmio == NULL || ops == NULL || ops->map == NULL ||
        ops->unmap == NULL)
        return QM_ERR_INVALID;
    mmio->ops = *ops;
    mmio->context = context;
    qm_spinlock_init(&mmio->lock);
    for (i = 0U; i < QM_PCI_MMIO_MAX_MAPPINGS; ++i) {
        qm_pci_mmio_region_t *region = &mmio->regions[i];
        region->virtual_base = NULL;
        region->physical_base = 0U;
        region->size = 0U;
        region->refcount = 0U;
        region->address_bus = 0U;
        region->address_device = 0U;
        region->address_function = 0U;
        region->bar_index = 0U;
        region->in_use = 0U;
    }
    return QM_OK;
}

qm_status_t qm_pci_mmio_map_bar(qm_pci_mmio_t *mmio,
                                const qm_pci_device_t *device,
                                const qm_pci_bar_t *bar,
                                uint32_t flags,
                                void **out_mapping)
{
    uint64_t size;
    uint64_t aligned_base;
    uint64_t page_offset;
    volatile void *mapping = NULL;
    uint32_t index = QM_PCI_MMIO_MAX_MAPPINGS;
    uintptr_t irq_flags;
    qm_status_t status;
    uint32_t i;

    if (out_mapping != NULL)
        *out_mapping = NULL;
    if (mmio == NULL || device == NULL || bar == NULL || out_mapping == NULL)
        return QM_ERR_INVALID;
    if ((flags & ~QM_PCI_MMIO_CACHE_MASK) != 0U)
        return QM_ERR_INVALID;
    if (bar->is_io != 0U)
        return QM_ERR_NOT_SUPPORTED;
    if (bar->size == 0U ||
        bar->size > (UINT64_MAX - 2U * QM_PCI_MMIO_PAGE_SIZE))
        return QM_ERR_RANGE;
    /* An unassigned BAR (firmware left it at 0) must not be mapped. */
    if (bar->base == 0U)
        return QM_ERR_STATE;

    aligned_base = bar->base & ~(QM_PCI_MMIO_PAGE_SIZE - 1U);
    /* The mapping starts at the page boundary, so it must also cover the
     * skipped leading bytes of a BAR that is not page aligned. */
    page_offset = bar->base - aligned_base;
    size = (page_offset + bar->size + QM_PCI_MMIO_PAGE_SIZE - 1U) &
        ~(QM_PCI_MMIO_PAGE_SIZE - 1U);
    if (size == 0U || aligned_base + size < aligned_base)
        return QM_ERR_RANGE;

    irq_flags = qm_spin_lock_irqsave(&mmio->lock);
    if (pci_mmio_region_lookup_locked(mmio, device, bar->index,
                                      &index) == QM_OK) {
        mmio->regions[index].refcount++;
        *out_mapping = (void *)(uintptr_t)mmio->regions[index].virtual_base;
        qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);
        return QM_OK;
    }
    for (i = 0U; i < QM_PCI_MMIO_MAX_MAPPINGS; ++i) {
        if (mmio->regions[i].in_use == 0U) {
            index = i;
            break;
        }
    }
    if (index == QM_PCI_MMIO_MAX_MAPPINGS) {
        qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);
        return QM_ERR_NO_SPACE;
    }
    /* The map callback may sleep or touch page tables: do it unlocked. */
    qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);

    status = mmio->ops.map(mmio->context, aligned_base, (size_t)size, flags,
                           &mapping);
    if (status != QM_OK || mapping == NULL)
        return status == QM_OK ? QM_ERR_IO : status;

    irq_flags = qm_spin_lock_irqsave(&mmio->lock);
    /* Re-check: another CPU may have raced us on the same BAR. */
    if (pci_mmio_region_lookup_locked(mmio, device, bar->index,
                                      &index) == QM_OK) {
        mmio->regions[index].refcount++;
        *out_mapping = (void *)(uintptr_t)mmio->regions[index].virtual_base;
        qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);
        mmio->ops.unmap(mmio->context, mapping, (size_t)size);
        return QM_OK;
    }
    for (i = 0U; i < QM_PCI_MMIO_MAX_MAPPINGS; ++i) {
        if (mmio->regions[i].in_use == 0U) {
            index = i;
            break;
        }
    }
    if (index == QM_PCI_MMIO_MAX_MAPPINGS) {
        qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);
        mmio->ops.unmap(mmio->context, mapping, (size_t)size);
        return QM_ERR_NO_SPACE;
    }
    {
        qm_pci_mmio_region_t *region = &mmio->regions[index];
        region->virtual_base = mapping;
        region->physical_base = aligned_base;
        region->size = size;
        region->refcount = 1U;
        region->address_bus = device->address.bus;
        region->address_device = device->address.device;
        region->address_function = device->address.function;
        region->bar_index = bar->index;
        region->in_use = 1U;
    }
    *out_mapping = (void *)(uintptr_t)mapping;
    qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);
    return QM_OK;
}

qm_status_t qm_pci_mmio_unmap_bar(qm_pci_mmio_t *mmio,
                                  const qm_pci_device_t *device,
                                  const qm_pci_bar_t *bar)
{
    uintptr_t irq_flags;
    uint32_t index = 0U;
    qm_status_t status;
    volatile void *mapping;
    uint64_t size;

    if (mmio == NULL || device == NULL || bar == NULL)
        return QM_ERR_INVALID;

    irq_flags = qm_spin_lock_irqsave(&mmio->lock);
    status = pci_mmio_region_lookup_locked(mmio, device, bar->index, &index);
    if (status != QM_OK) {
        qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);
        return status;
    }
    if (mmio->regions[index].refcount > 1U) {
        mmio->regions[index].refcount--;
        qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);
        return QM_OK;
    }
    mapping = mmio->regions[index].virtual_base;
    size = mmio->regions[index].size;
    mmio->regions[index].in_use = 0U;
    mmio->regions[index].virtual_base = NULL;
    mmio->regions[index].refcount = 0U;
    mmio->regions[index].size = 0U;
    qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);

    mmio->ops.unmap(mmio->context, mapping, (size_t)size);
    return QM_OK;
}

uint32_t qm_pci_mmio_active_count(qm_pci_mmio_t *mmio)
{
    uintptr_t irq_flags;
    uint32_t i;
    uint32_t count = 0U;

    if (mmio == NULL)
        return 0U;
    irq_flags = qm_spin_lock_irqsave(&mmio->lock);
    for (i = 0U; i < QM_PCI_MMIO_MAX_MAPPINGS; ++i) {
        if (mmio->regions[i].in_use != 0U)
            ++count;
    }
    qm_spin_unlock_irqrestore(&mmio->lock, irq_flags);
    return count;
}
