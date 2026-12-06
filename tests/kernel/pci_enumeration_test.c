#include "qmjy/pci.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

struct fake_function {
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint32_t id;
    uint32_t command_status;
    uint32_t class_register;
    uint32_t header_register;
    uint32_t bus_numbers;
    uint32_t bars[QM_PCI_MAX_BARS];
    uint32_t bar_masks[QM_PCI_MAX_BARS];
    uint8_t bar_probe[QM_PCI_MAX_BARS];
};

struct fake_config {
    struct fake_function *functions;
    size_t function_count;
    uint32_t reads;
    uint32_t writes;
};

struct visit_state {
    qm_pci_address_t seen[4];
    uint32_t count;
    uint32_t stop_after;
};

static struct fake_function *fake_find(struct fake_config *config,
                                       qm_pci_address_t address)
{
    size_t i;
    for (i = 0; i < config->function_count; ++i) {
        struct fake_function *fn = &config->functions[i];
        if (fn->bus == address.bus && fn->device == address.device &&
            fn->function == address.function)
            return fn;
    }
    return NULL;
}

static qm_status_t fake_read32(void *context, qm_pci_address_t address,
                               uint16_t offset, uint32_t *value)
{
    struct fake_config *config = (struct fake_config *)context;
    struct fake_function *fn;
    if (config == NULL || value == NULL || (offset & 3U) != 0 ||
        offset >= QM_PCI_CONFIG_SPACE_SIZE ||
        address.device >= QM_PCI_MAX_DEVICE ||
        address.function >= QM_PCI_MAX_FUNCTION)
        return QM_ERR_INVALID;

    ++config->reads;
    fn = fake_find(config, address);
    if (fn == NULL) {
        *value = 0xFFFFFFFFU;
        return QM_OK;
    }
    switch (offset) {
    case 0x00U: *value = fn->id; return QM_OK;
    case 0x04U: *value = fn->command_status; return QM_OK;
    case 0x08U: *value = fn->class_register; return QM_OK;
    case 0x0CU: *value = fn->header_register; return QM_OK;
    case 0x18U:
        if (((fn->class_register >> 24) & 0xFFU) == QM_PCI_CLASS_BRIDGE &&
            ((fn->class_register >> 16) & 0xFFU) == QM_PCI_SUBCLASS_PCI_BRIDGE) {
            *value = fn->bus_numbers;
            return QM_OK;
        }
        /* Fall through to the BAR window for type-0 devices. */
        /* FALLTHROUGH */
    default:
        if (offset >= 0x10U && offset < 0x28U) {
            uint32_t index = (uint32_t)(offset - 0x10U) / 4U;
            *value = fn->bar_probe[index] ? fn->bar_masks[index] : fn->bars[index];
            return QM_OK;
        }
        *value = 0U;
        return QM_OK;
    }
}

static qm_status_t fake_write32(void *context, qm_pci_address_t address,
                                uint16_t offset, uint32_t value)
{
    struct fake_config *config = (struct fake_config *)context;
    struct fake_function *fn;
    uint32_t index;
    if (config == NULL || (offset & 3U) != 0)
        return QM_ERR_INVALID;
    fn = fake_find(config, address);
    if (fn == NULL)
        return QM_ERR_NOT_FOUND;
    ++config->writes;
    if (offset == 0x04U) {
        fn->command_status = (fn->command_status & 0xFFFF0000U) |
                             (value & 0xFFFFU);
        return QM_OK;
    }
    if (offset < 0x10U || offset >= 0x28U)
        return QM_ERR_INVALID;
    index = (uint32_t)(offset - 0x10U) / 4U;
    if (value == 0xFFFFFFFFU)
        fn->bar_probe[index] = 1U;
    else {
        fn->bars[index] = value;
        fn->bar_probe[index] = 0U;
    }
    return QM_OK;
}

static qm_status_t visit_device(void *context, const qm_pci_device_t *device)
{
    struct visit_state *state = (struct visit_state *)context;
    assert(state != NULL && device != NULL);
    assert(state->count < 4U);
    state->seen[state->count] = device->address;
    ++state->count;
    if (device->address.bus == 0U && device->address.device == 1U &&
        device->address.function == 0U) {
        assert(device->vendor_id == 0x1234U);
        assert(device->device_id == 0x5678U);
        assert(device->command == 0x0007U);
        assert(device->revision_id == 0x02U);
        assert(device->programming_interface == 0x01U);
        assert(device->subclass == 0x06U);
        assert(device->class_code == 0x01U);
        assert((device->header_type & 0x80U) != 0U);
    }
    if (device->class_code == QM_PCI_CLASS_BRIDGE &&
        device->subclass == QM_PCI_SUBCLASS_PCI_BRIDGE) {
        assert(device->secondary_bus == 2U);
        assert(device->subordinate_bus == 2U);
    }
    if (state->stop_after != 0U && state->count == state->stop_after)
        return QM_ERR_INTERRUPTED;
    return QM_OK;
}

static uint32_t g_driver_probe_count;
static uint32_t g_driver_remove_count;
static void ide_remove(void *context, const qm_pci_device_t *device)
{
    (void)context;
    assert(device != NULL);
    assert(device->address.bus == 0U && device->address.device == 1U &&
           device->address.function == 0U);
    assert(device->vendor_id == 0x1234U && device->device_id == 0x5678U);
    assert(device->class_code == QM_PCI_CLASS_MASS_STORAGE);
    assert(device->subclass == QM_PCI_SUBCLASS_IDE);
    ++g_driver_remove_count;
}
static qm_status_t ide_probe(void *context, const qm_pci_device_t *device)
{
    (void)context;
    assert(device->class_code == QM_PCI_CLASS_MASS_STORAGE);
    assert(device->subclass == QM_PCI_SUBCLASS_IDE);
    ++g_driver_probe_count;
    return QM_OK;
}

int main(void)
{
    struct fake_function functions[] = {
        { .bus = 0U, .device = 1U, .function = 0U,
          .id = 0x56781234U, .command_status = 0x00000007U,
          .class_register = 0x01060102U, .header_register = 0x00800000U,
          .bars = { 0x80000000U, 0x0000C001U, 0x2000000CU, 0x00000012U, 0U, 0U },
          .bar_masks = { 0xFFFFF000U, 0xFFFFFFE1U, 0xFFFE000CU, 0xFFFFFFFFU, 0U, 0U } },
        { .bus = 0U, .device = 1U, .function = 3U,
          .id = 0x11111234U, .command_status = 0U,
          .class_register = 0x02000001U, .header_register = 0U },
        { .bus = 0U, .device = 2U, .function = 0U,
          .id = 0x22228086U, .command_status = 0U,
          .class_register = 0x06040000U, .header_register = 0x00010000U,
          .bus_numbers = 0x00020200U },
        { .bus = 2U, .device = 4U, .function = 0U,
          .id = 0xAABB8086U, .command_status = 0x00100003U,
          .class_register = 0x02000001U, .header_register = 0U }
    };
    const qm_pci_config_ops_t ops = { fake_read32, fake_write32 };
    struct fake_config config = { functions, 4U, 0U, 0U };
    struct visit_state state = {{{0}}, 0U, 0U};
    uint32_t count = 99U;
    qm_pci_bar_t bars[6];
    qm_pci_device_t ide_device;
    const char *driver_name = NULL;
    static const qm_pci_id_t ide_ids[] = {
        { QM_PCI_ANY_ID, QM_PCI_ANY_ID, QM_PCI_CLASS_MASS_STORAGE,
          QM_PCI_SUBCLASS_IDE, QM_PCI_ANY_CLASS }
    };
    static const qm_pci_driver_t ide_driver = {
        "legacy-ide", ide_ids, 1U, ide_probe, ide_remove, NULL
    };

    assert(qm_pci_enumerate(NULL, &config, visit_device, &state,
                            &count) == QM_ERR_INVALID);
    assert(count == 0U);
    assert(qm_pci_enumerate(&ops, &config, visit_device, &state,
                            NULL) == QM_ERR_INVALID);

    assert(qm_pci_enumerate(&ops, &config, visit_device, &state,
                            &count) == QM_OK);
    assert(count == 4U && state.count == 4U);
    assert(state.seen[0].bus == 0U && state.seen[0].device == 1U &&
           state.seen[0].function == 0U);
    assert(state.seen[1].bus == 0U && state.seen[1].device == 1U &&
           state.seen[1].function == 3U);
    assert(state.seen[2].bus == 0U && state.seen[2].device == 2U &&
           state.seen[2].function == 0U);
    assert(state.seen[3].bus == 2U && state.seen[3].device == 4U &&
           state.seen[3].function == 0U);

    state.count = 0U;
    state.stop_after = 2U;
    count = 0U;
    assert(qm_pci_enumerate(&ops, &config, visit_device, &state,
                            &count) == QM_ERR_INTERRUPTED);
    assert(count == 2U && state.count == 2U);

    state.count = 0U;
    state.stop_after = 0U;
    assert(qm_pci_enumerate(&ops, &config, visit_device, &state,
                            &count) == QM_OK);
    ide_device.address.bus = 0U;
    ide_device.address.device = 1U;
    ide_device.address.function = 0U;
    ide_device.vendor_id = 0x1234U;
    ide_device.device_id = 0x5678U;
    ide_device.command = 7U;
    ide_device.status = 0U;
    ide_device.revision_id = 2U;
    ide_device.programming_interface = 1U;
    ide_device.subclass = QM_PCI_SUBCLASS_IDE;
    ide_device.class_code = QM_PCI_CLASS_MASS_STORAGE;
    ide_device.header_type = 0x80U;
    ide_device.secondary_bus = 0U;
    ide_device.subordinate_bus = 0U;

    {
        qm_status_t bar_status = qm_pci_probe_bars(&ops, &config, &ide_device,
                                                    bars, 6U, &count);
        assert(bar_status == QM_OK);
    }
    assert(count == 3U);
    assert(bars[0].index == 0U && !bars[0].is_io &&
           bars[0].base == 0x80000000ULL && bars[0].size == 0x1000ULL);
    assert(bars[1].index == 1U && bars[1].is_io &&
           bars[1].base == 0xC000ULL && bars[1].size == 0x20ULL);
    assert(bars[2].index == 2U && bars[2].is_64_bit &&
           bars[2].base == 0x1220000000ULL && bars[2].size == 0x20000ULL);
    assert(functions[0].bars[0] == 0x80000000U);
    assert(functions[0].bars[1] == 0x0000C001U);
    assert(functions[0].bars[2] == 0x2000000CU);
    assert(functions[0].bars[3] == 0x00000012U);
    assert((functions[0].command_status & 0xFFFFU) == 0x0007U);
    assert(qm_pci_probe_bars(&ops, &config, &ide_device, bars, 1U,
                             &count) == QM_ERR_NO_SPACE);
    assert(count == 3U);

    assert(qm_pci_driver_register(&ide_driver) == QM_OK);
    assert(qm_pci_driver_register(&ide_driver) == QM_ERR_EXISTS);
    assert(qm_pci_driver_bind_device(&ide_device) == QM_OK);
    assert(g_driver_probe_count == 1U);
    assert(qm_pci_driver_binding_name(ide_device.address,
                                      &driver_name) == QM_OK);
    assert(strcmp(driver_name, "legacy-ide") == 0);
    assert(qm_pci_driver_bind_device(&ide_device) == QM_ERR_EXISTS);
    assert(qm_pci_bind_registered_visit(NULL, &ide_device) == QM_OK);
    assert(qm_pci_driver_unbind_device(ide_device.address) == QM_OK);
    assert(g_driver_remove_count == 1U);
    assert(qm_pci_driver_binding_name(ide_device.address, &driver_name) ==
           QM_ERR_NOT_FOUND);
    ide_device.address.device = 7U;
    ide_device.class_code = 0x02U;
    ide_device.subclass = 0x00U;
    assert(qm_pci_driver_bind_device(&ide_device) == QM_ERR_NOT_FOUND);

    puts("PCI bridge topology, multifunction, BAR probing and driver binding: PASS");
    return 0;
}
