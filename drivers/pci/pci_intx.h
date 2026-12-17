#ifndef QMJY_PCI_INTX_H
#define QMJY_PCI_INTX_H

/*
 * PCI INTx (legacy interrupt pin) routing onto the IOAPIC.
 *
 * The PCI specification requires the interrupt pin to be rotated per slot
 * (the "swizzle"), and firmware normally describes the resulting GSI through
 * _PRT.  Without ACPI interrupt-source data this module applies the standard
 * 4-slot rotation onto a platform-provided PIRQ base GSI.
 */

#include <stdint.h>
#include "qmjy/error.h"
#include "qmjy/pci.h"
#include "../../arch/x86_64/apic/ioapic.h"

#define QM_PCI_INTX_PIN_NONE 0U
#define QM_PCI_INTX_MAX_PIN 4U

/* Rotates pin (1..4) by the slot/device number; 0 for an invalid pin. */
uint8_t qm_pci_intx_swizzle(uint32_t slot, uint8_t pin);

/*
 * Reads the interrupt line/pin from config space offset 0x3C and programs the
 * IOAPIC redirection entry for the swizzled GSI.  A device reporting pin 0
 * (no INTx) returns QM_ERR_NOT_SUPPORTED.
 */
qm_status_t qm_pci_intx_route(const qm_pci_config_ops_t *ops,
                              void *config_context,
                              const qm_pci_device_t *device,
                              qm_ioapic_t *ioapic,
                              uint32_t pirq_base_gsi,
                              uint8_t vector,
                              uint8_t destination_apic_id,
                              uint32_t flags,
                              uint32_t *out_gsi);

#endif
