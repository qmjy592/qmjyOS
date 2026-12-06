#ifndef QMJY_PCI_IDE_H
#define QMJY_PCI_IDE_H

#include "qmjy/error.h"
#include <stdint.h>

/* Registers a legacy-compatible PCI IDE matcher and scans the PCI hierarchy. */
qm_status_t qm_pci_ide_discover(uint32_t *out_pci_device_count,
                                uint32_t *out_legacy_ide_count);

#endif
