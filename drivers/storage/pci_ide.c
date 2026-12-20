#include "pci_ide.h"

#include <stddef.h>

#include "../block/ide_pio.h"

#define PCI_COMMAND_IO_SPACE 0x0001U
#define PCI_IDE_NATIVE_PRIMARY 0x02U
#define PCI_IDE_NATIVE_SECONDARY 0x08U

struct pci_ide_discovery_state {
    qm_pci_ide_attach_fn attach;
    void *attach_context;
    uint32_t bound_count;
    qm_bool_t active;
};

static struct pci_ide_discovery_state g_discovery;
static qm_bool_t g_legacy_ide_attached;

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

static qm_status_t pci_ide_probe(void *context,
                                 const qm_pci_device_t *device)
{
    struct pci_ide_discovery_state *state =
        (struct pci_ide_discovery_state *)context;
    qm_status_t status;

    if (state == NULL || device == NULL || !state->active ||
        state->attach == NULL)
        return QM_ERR_STATE;
    if (device->class_code != QM_PCI_CLASS_MASS_STORAGE ||
        device->subclass != QM_PCI_SUBCLASS_IDE)
        return QM_ERR_NOT_SUPPORTED;

    /*
     * The PIO backend owns only the compatibility-mode primary channel.
     * Native-mode controllers require BAR allocation and a native-channel
     * backend, so do not claim them.
     */
    if ((device->programming_interface &
         (PCI_IDE_NATIVE_PRIMARY | PCI_IDE_NATIVE_SECONDARY)) != 0U)
        return QM_ERR_NOT_SUPPORTED;
    if ((device->command & PCI_COMMAND_IO_SPACE) == 0U)
        return QM_ERR_PERMISSION;
    if (g_legacy_ide_attached)
        return QM_ERR_NOT_SUPPORTED;

    status = state->attach(state->attach_context, device);
    if (status != QM_OK)
        return status;

    g_legacy_ide_attached = QM_TRUE;
    return QM_OK;
}

static qm_status_t pci_ide_visit(void *context,
                                 const qm_pci_device_t *device)
{
    struct pci_ide_discovery_state *state =
        (struct pci_ide_discovery_state *)context;
    qm_status_t status;
    const char *name = NULL;

    if (state == NULL || device == NULL)
        return QM_ERR_INVALID;

    status = qm_pci_driver_bind_device(device);
    if (status != QM_OK && status != QM_ERR_EXISTS &&
        status != QM_ERR_NOT_FOUND && status != QM_ERR_NOT_SUPPORTED &&
        status != QM_ERR_PERMISSION)
        return status;

    if (qm_pci_driver_binding_name(device->address, &name) == QM_OK &&
        pci_ide_name_equal(name, "qmjy-legacy-ide-pio"))
        ++state->bound_count;
    return QM_OK;
}

static qm_status_t pci_ide_attach_hardware(
    void *context,
    const qm_pci_device_t *device)
{
    (void)context;
    (void)device;

    /*
     * Probe the primary legacy channel only after a compatible PCI IDE
     * function has been bound. A controller without an ATA disk is simply
     * not a usable block device.
     */
    return qm_ide_pio_init() == QM_OK ? QM_OK : QM_ERR_NOT_FOUND;
}

static qm_status_t pci_ide_discover_run(
    const qm_pci_config_ops_t *ops,
    void *config_context,
    qm_pci_ide_attach_fn attach,
    void *attach_context,
    int use_hardware,
    uint32_t *out_pci_device_count,
    uint32_t *out_legacy_ide_count)
{
    static const qm_pci_id_t ids[] = {
        { QM_PCI_ANY_ID, QM_PCI_ANY_ID, QM_PCI_CLASS_MASS_STORAGE,
          QM_PCI_SUBCLASS_IDE, QM_PCI_ANY_CLASS }
    };
    static const qm_pci_driver_t driver = {
        "qmjy-legacy-ide-pio", ids, 1U, pci_ide_probe, NULL, &g_discovery
    };
    qm_status_t status;
    uint32_t count = 0U;

    if (out_pci_device_count != NULL)
        *out_pci_device_count = 0U;
    if (out_legacy_ide_count != NULL)
        *out_legacy_ide_count = 0U;
    if (out_pci_device_count == NULL || out_legacy_ide_count == NULL ||
        attach == NULL || (!use_hardware &&
        (ops == NULL || ops->read32 == NULL)))
        return QM_ERR_INVALID;
    if (g_discovery.active)
        return QM_ERR_BUSY;

    g_discovery.attach = attach;
    g_discovery.attach_context = attach_context;
    g_discovery.bound_count = 0U;
    g_discovery.active = QM_TRUE;

    status = qm_pci_driver_register(&driver);
    if (status == QM_ERR_EXISTS)
        status = QM_OK;
    if (status == QM_OK) {
        if (use_hardware)
            status = qm_pci_enumerate_hardware(
                pci_ide_visit, &g_discovery, &count);
        else
            status = qm_pci_enumerate(
                ops, config_context, pci_ide_visit, &g_discovery, &count);
    }

    *out_pci_device_count = count;
    *out_legacy_ide_count = g_discovery.bound_count;
    g_discovery.active = QM_FALSE;
    g_discovery.attach = NULL;
    g_discovery.attach_context = NULL;
    return status;
}

qm_status_t qm_pci_ide_discover_with_ops(
    const qm_pci_config_ops_t *ops,
    void *config_context,
    qm_pci_ide_attach_fn attach,
    void *attach_context,
    uint32_t *out_pci_device_count,
    uint32_t *out_legacy_ide_count)
{
    if (out_pci_device_count != NULL)
        *out_pci_device_count = 0U;
    if (out_legacy_ide_count != NULL)
        *out_legacy_ide_count = 0U;
    if (ops == NULL || ops->read32 == NULL || attach == NULL)
        return QM_ERR_INVALID;
    return pci_ide_discover_run(
        ops, config_context, attach, attach_context, 0,
        out_pci_device_count, out_legacy_ide_count);
}

qm_status_t qm_pci_ide_discover(uint32_t *out_pci_device_count,
                                uint32_t *out_legacy_ide_count)
{
    return pci_ide_discover_run(
        NULL, NULL, pci_ide_attach_hardware, NULL, 1,
        out_pci_device_count, out_legacy_ide_count);
}
