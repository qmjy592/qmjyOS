#ifndef QMJY_PCI_IDE_H
#define QMJY_PCI_IDE_H

#include "qmjy/error.h"
#include "qmjy/pci.h"
#include <stdint.h>

typedef qm_status_t (*qm_pci_ide_attach_fn)(
    void *context,
    const qm_pci_device_t *device);

/*
 * Scans an injected PCI configuration backend and attaches the first
 * usable legacy-compatible IDE controller. Intended for host tests and
 * platform integrations with their own configuration-space backend.
 */
qm_status_t qm_pci_ide_discover_with_ops(
    const qm_pci_config_ops_t *ops,
    void *config_context,
    qm_pci_ide_attach_fn attach,
    void *attach_context,
    uint32_t *out_pci_device_count,
    uint32_t *out_legacy_ide_count);

/* Registers the legacy IDE PIO backend and scans hardware PCI configuration. */
qm_status_t qm_pci_ide_discover(uint32_t *out_pci_device_count,
                                uint32_t *out_legacy_ide_count);

#endif
