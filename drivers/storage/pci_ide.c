#include "pci_ide.h"
#include <stddef.h>
#include "qmjy/pci.h"

static uint32_t g_legacy_ide_count;

static int pci_ide_name_equal(const char *left, const char *right)
{
    if (left == NULL || right == NULL)
        return 0;
    while (*left != '\0' && *right != '\0') {
        if (*left++ != *right++)
            return 0;
    }
    return *left == *right;
}

static qm_status_t pci_ide_visit(void *context,
                                 const qm_pci_device_t *device)
{
    qm_status_t status;
    const char *name = NULL;
    (void)context;
    status = qm_pci_driver_bind_device(device);
    if (status != QM_OK && status != QM_ERR_EXISTS &&
        status != QM_ERR_NOT_FOUND)
        return status;
    if (qm_pci_driver_binding_name(device->address, &name) == QM_OK &&
        pci_ide_name_equal(name, "qmjy-legacy-ide"))
        ++g_legacy_ide_count;
    return QM_OK;
}

static qm_status_t pci_ide_probe(void *context,
                                 const qm_pci_device_t *device)
{
    (void)context;
    if (device == NULL || device->class_code != QM_PCI_CLASS_MASS_STORAGE ||
        device->subclass != QM_PCI_SUBCLASS_IDE)
        return QM_ERR_NOT_SUPPORTED;

    /*
     * The current PIO backend uses compatibility-mode legacy ports.
     * Native-mode BAR programming is deliberately rejected until a native
     * channel/resource backend is present.
     */
    if ((device->programming_interface & 0x0AU) != 0U)
        return QM_ERR_NOT_SUPPORTED;

    ++g_legacy_ide_count;
    return QM_OK;
}

qm_status_t qm_pci_ide_discover(uint32_t *out_pci_device_count,
                                uint32_t *out_legacy_ide_count)
{
    static const qm_pci_id_t ids[] = {
        { QM_PCI_ANY_ID, QM_PCI_ANY_ID, QM_PCI_CLASS_MASS_STORAGE,
          QM_PCI_SUBCLASS_IDE, QM_PCI_ANY_CLASS }
    };
    static const qm_pci_driver_t driver = {
        "qmjy-legacy-ide-pio", ids, 1U, pci_ide_probe, NULL, NULL
    };
    qm_status_t status;
    uint32_t count = 0U;

    if (out_pci_device_count == NULL || out_legacy_ide_count == NULL)
        return QM_ERR_INVALID;
    *out_pci_device_count = 0U;
    *out_legacy_ide_count = 0U;
    g_legacy_ide_count = 0U;

    status = qm_pci_driver_register(&driver);
    if (status != QM_OK && status != QM_ERR_EXISTS)
        return status;
    status = qm_pci_enumerate_hardware(pci_ide_visit, NULL, &count);
    *out_pci_device_count = count;
    *out_legacy_ide_count = g_legacy_ide_count;
    return status;
}
