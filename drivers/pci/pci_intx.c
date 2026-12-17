#include "pci_intx.h"

#include <stddef.h>

#define PCI_INTERRUPT_REGISTER 0x3CU
#define PCI_INTERRUPT_LINE_MASK 0xFFU
#define PCI_INTERRUPT_PIN_SHIFT 8U
#define PCI_INTERRUPT_PIN_MASK 0xFFU

uint8_t qm_pci_intx_swizzle(uint32_t slot, uint8_t pin)
{
    if (pin < 1U || pin > QM_PCI_INTX_MAX_PIN)
        return QM_PCI_INTX_PIN_NONE;
    return (uint8_t)(((uint32_t)(pin - 1U) + (slot & 3U)) & 3U) + 1U;
}

qm_status_t qm_pci_intx_route(const qm_pci_config_ops_t *ops,
                              void *config_context,
                              const qm_pci_device_t *device,
                              qm_ioapic_t *ioapic,
                              uint32_t pirq_base_gsi,
                              uint8_t vector,
                              uint8_t destination_apic_id,
                              uint32_t flags,
                              uint32_t *out_gsi)
{
    uint32_t interrupt_register = 0U;
    uint8_t pin;
    uint8_t swizzled;
    uint32_t slot;
    uint32_t gsi;
    qm_status_t status;

    if (out_gsi != NULL)
        *out_gsi = 0U;
    if (ops == NULL || ops->read32 == NULL || device == NULL ||
        ioapic == NULL || out_gsi == NULL)
        return QM_ERR_INVALID;

    status = ops->read32(config_context, device->address,
                         PCI_INTERRUPT_REGISTER, &interrupt_register);
    if (status != QM_OK)
        return status;

    pin = (uint8_t)((interrupt_register >> PCI_INTERRUPT_PIN_SHIFT) &
                    PCI_INTERRUPT_PIN_MASK);
    if (pin == QM_PCI_INTX_PIN_NONE || pin > QM_PCI_INTX_MAX_PIN)
        return QM_ERR_NOT_SUPPORTED;

    /* The standard swizzle rotates by the device number on the bus. */
    slot = (uint32_t)device->address.device;
    swizzled = qm_pci_intx_swizzle(slot, pin);
    if (swizzled == QM_PCI_INTX_PIN_NONE)
        return QM_ERR_INVALID;

    if (pirq_base_gsi > UINT32_MAX - (uint32_t)(swizzled - 1U))
        return QM_ERR_OVERFLOW;
    gsi = pirq_base_gsi + (uint32_t)(swizzled - 1U);

    status = qm_ioapic_route_gsi(ioapic, gsi, vector, destination_apic_id,
                                 flags);
    if (status != QM_OK)
        return status;
    *out_gsi = gsi;
    return QM_OK;
}
