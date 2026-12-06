#include "qmjy/pci.h"
#include "qmjy/spinlock.h"

#include <stddef.h>

#define PCI_CONFIG_ADDRESS_PORT 0x0CF8U
#define PCI_CONFIG_DATA_PORT    0x0CFCU
#define PCI_BRIDGE_BUS_NUMBERS  0x18U
#define PCI_BAR0_OFFSET         0x10U
#define PCI_HEADER_NORMAL       0x00U
#define PCI_HEADER_BRIDGE       0x01U
#define PCI_HEADER_CARDBUS      0x02U

struct pci_scan_state {
    const qm_pci_config_ops_t *ops;
    void *config_context;
    qm_pci_visit_fn visit;
    void *visit_context;
    uint8_t visited[QM_PCI_MAX_BUS];
    uint32_t count;
};

struct pci_binding_record {
    qm_bool_t used;
    qm_bool_t probing;
    qm_pci_address_t address;
    qm_pci_device_t device;
    const qm_pci_driver_t *driver;
};

static const qm_pci_driver_t *g_pci_drivers[QM_PCI_MAX_DRIVERS];
static struct pci_binding_record g_pci_bindings[QM_PCI_MAX_BINDINGS];
static qm_spinlock_t g_pci_registry_lock = QM_SPINLOCK_INITIALIZER;

static qm_status_t pci_read_config_hardware(void *context,
                                             qm_pci_address_t address,
                                             uint16_t offset,
                                             uint32_t *value)
{
    uint32_t config_address;
    (void)context;

    if (value == NULL || address.device >= QM_PCI_MAX_DEVICE ||
        address.function >= QM_PCI_MAX_FUNCTION ||
        (offset & 3U) != 0 || offset >= QM_PCI_CONFIG_SPACE_SIZE)
        return QM_ERR_INVALID;

#if defined(__i386__) || defined(__x86_64__)
#ifdef VM_HOST_TEST
    return QM_ERR_NOT_SUPPORTED;
#else
    {
        uintptr_t flags;
        uint32_t result;
        config_address = 0x80000000U |
            ((uint32_t)address.bus << 16) |
            ((uint32_t)address.device << 11) |
            ((uint32_t)address.function << 8) |
            (uint32_t)offset;
        __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) :: "memory");
        __asm__ volatile("outl %0, %w1" :: "a"(config_address),
                         "Nd"((uint16_t)PCI_CONFIG_ADDRESS_PORT));
        __asm__ volatile("inl %w1, %0" : "=a"(result)
                         : "Nd"((uint16_t)PCI_CONFIG_DATA_PORT));
        if ((flags & (1UL << 9)) != 0)
            __asm__ volatile("sti" ::: "memory");
        *value = result;
        return QM_OK;
    }
#endif
#else
    (void)config_address;
    return QM_ERR_NOT_SUPPORTED;
#endif
}

static qm_status_t pci_write_config_hardware(void *context,
                                              qm_pci_address_t address,
                                              uint16_t offset,
                                              uint32_t value)
{
    uint32_t config_address;
    (void)context;

    if (address.device >= QM_PCI_MAX_DEVICE ||
        address.function >= QM_PCI_MAX_FUNCTION ||
        (offset & 3U) != 0 || offset >= QM_PCI_CONFIG_SPACE_SIZE)
        return QM_ERR_INVALID;

#if defined(__i386__) || defined(__x86_64__)
#ifdef VM_HOST_TEST
    (void)value;
    return QM_ERR_NOT_SUPPORTED;
#else
    {
        uintptr_t flags;
        config_address = 0x80000000U |
            ((uint32_t)address.bus << 16) |
            ((uint32_t)address.device << 11) |
            ((uint32_t)address.function << 8) |
            (uint32_t)offset;
        __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) :: "memory");
        __asm__ volatile("outl %0, %w1" :: "a"(config_address),
                         "Nd"((uint16_t)PCI_CONFIG_ADDRESS_PORT));
        __asm__ volatile("outl %0, %w1" :: "a"(value),
                         "Nd"((uint16_t)PCI_CONFIG_DATA_PORT));
        if ((flags & (1UL << 9)) != 0)
            __asm__ volatile("sti" ::: "memory");
        return QM_OK;
    }
#endif
#else
    (void)config_address;
    (void)value;
    return QM_ERR_NOT_SUPPORTED;
#endif
}

static qm_status_t pci_read(const qm_pci_config_ops_t *ops,
                            void *config_context,
                            qm_pci_address_t address,
                            uint16_t offset,
                            uint32_t *value)
{
    if (ops == NULL || ops->read32 == NULL || value == NULL ||
        address.device >= QM_PCI_MAX_DEVICE ||
        address.function >= QM_PCI_MAX_FUNCTION ||
        (offset & 3U) != 0 || offset >= QM_PCI_CONFIG_SPACE_SIZE)
        return QM_ERR_INVALID;
    return ops->read32(config_context, address, offset, value);
}

static qm_status_t pci_write(const qm_pci_config_ops_t *ops,
                             void *config_context,
                             qm_pci_address_t address,
                             uint16_t offset,
                             uint32_t value)
{
    if (ops == NULL || ops->write32 == NULL ||
        address.device >= QM_PCI_MAX_DEVICE ||
        address.function >= QM_PCI_MAX_FUNCTION ||
        (offset & 3U) != 0 || offset >= QM_PCI_CONFIG_SPACE_SIZE)
        return QM_ERR_NOT_SUPPORTED;
    return ops->write32(config_context, address, offset, value);
}

static qm_status_t pci_scan_bus(struct pci_scan_state *scan,
                                uint8_t bus,
                                uint32_t depth)
{
    uint32_t device;
    if (scan == NULL || depth > QM_PCI_MAX_BRIDGE_DEPTH)
        return QM_ERR_RANGE;
    if (scan->visited[bus])
        return QM_OK;
    scan->visited[bus] = 1U;

    for (device = 0; device < QM_PCI_MAX_DEVICE; ++device) {
        qm_pci_address_t address = { bus, (uint8_t)device, 0U };
        uint32_t id_register;
        uint32_t header_register;
        uint32_t function_count;
        uint32_t function;
        qm_status_t status;

        status = pci_read(scan->ops, scan->config_context, address,
                          0x00U, &id_register);
        if (status != QM_OK)
            return status;
        if ((id_register & 0xFFFFU) == 0xFFFFU)
            continue;
        status = pci_read(scan->ops, scan->config_context, address,
                          0x0CU, &header_register);
        if (status != QM_OK)
            return status;
        function_count = ((header_register >> 16) & 0x80U) != 0U ?
                         QM_PCI_MAX_FUNCTION : 1U;

        for (function = 0; function < function_count; ++function) {
            qm_pci_device_t found;
            uint32_t command_status;
            uint32_t class_register;
            uint32_t bus_numbers = 0U;

            address.function = (uint8_t)function;
            if (function != 0U) {
                status = pci_read(scan->ops, scan->config_context, address,
                                  0x00U, &id_register);
                if (status != QM_OK)
                    return status;
                if ((id_register & 0xFFFFU) == 0xFFFFU)
                    continue;
                status = pci_read(scan->ops, scan->config_context, address,
                                  0x0CU, &header_register);
                if (status != QM_OK)
                    return status;
            }
            status = pci_read(scan->ops, scan->config_context, address,
                              0x04U, &command_status);
            if (status != QM_OK)
                return status;
            status = pci_read(scan->ops, scan->config_context, address,
                              0x08U, &class_register);
            if (status != QM_OK)
                return status;

            found.address = address;
            found.vendor_id = (uint16_t)(id_register & 0xFFFFU);
            found.device_id = (uint16_t)(id_register >> 16);
            found.command = (uint16_t)(command_status & 0xFFFFU);
            found.status = (uint16_t)(command_status >> 16);
            found.revision_id = (uint8_t)(class_register & 0xFFU);
            found.programming_interface =
                (uint8_t)((class_register >> 8) & 0xFFU);
            found.subclass = (uint8_t)((class_register >> 16) & 0xFFU);
            found.class_code = (uint8_t)(class_register >> 24);
            found.header_type = (uint8_t)((header_register >> 16) & 0xFFU);
            found.secondary_bus = 0U;
            found.subordinate_bus = 0U;

            if (found.class_code == QM_PCI_CLASS_BRIDGE &&
                found.subclass == QM_PCI_SUBCLASS_PCI_BRIDGE &&
                (found.header_type & 0x7FU) == PCI_HEADER_BRIDGE) {
                status = pci_read(scan->ops, scan->config_context, address,
                                  PCI_BRIDGE_BUS_NUMBERS, &bus_numbers);
                if (status != QM_OK)
                    return status;
                found.secondary_bus = (uint8_t)(bus_numbers >> 8);
                found.subordinate_bus = (uint8_t)(bus_numbers >> 16);
                if (found.secondary_bus != 0U &&
                    ((uint8_t)bus_numbers != bus ||
                     found.subordinate_bus < found.secondary_bus))
                    return QM_ERR_CORRUPT;
            }

            if (scan->count == UINT32_MAX)
                return QM_ERR_OVERFLOW;
            ++scan->count;
            status = scan->visit(scan->visit_context, &found);
            if (status != QM_OK)
                return status;

            if (found.secondary_bus != 0U) {
                if (found.secondary_bus == bus ||
                    found.subordinate_bus < found.secondary_bus)
                    return QM_ERR_CORRUPT;
                status = pci_scan_bus(scan, found.secondary_bus, depth + 1U);
                if (status != QM_OK)
                    return status;
            }
        }
    }
    return QM_OK;
}

qm_status_t qm_pci_enumerate(const qm_pci_config_ops_t *ops,
                             void *config_context,
                             qm_pci_visit_fn visit,
                             void *visit_context,
                             uint32_t *out_device_count)
{
    struct pci_scan_state scan;
    qm_status_t status;

    if (out_device_count != NULL)
        *out_device_count = 0U;
    if (ops == NULL || ops->read32 == NULL || visit == NULL ||
        out_device_count == NULL)
        return QM_ERR_INVALID;

    scan.ops = ops;
    scan.config_context = config_context;
    scan.visit = visit;
    scan.visit_context = visit_context;
    scan.count = 0U;
    {
        uint32_t i;
        for (i = 0; i < QM_PCI_MAX_BUS; ++i)
            scan.visited[i] = 0U;
    }
    status = pci_scan_bus(&scan, 0U, 0U);
    *out_device_count = scan.count;
    return status;
}

qm_status_t qm_pci_probe_bars(const qm_pci_config_ops_t *ops,
                              void *config_context,
                              const qm_pci_device_t *device,
                              qm_pci_bar_t *bars,
                              uint32_t capacity,
                              uint32_t *out_count)
{
    uint32_t bar_limit;
    uint32_t index;
    uint32_t count = 0U;
    uint32_t command_status = 0U;
    uint16_t saved_command;
    int command_disabled = 0;
    qm_status_t final_status = QM_OK;

    if (out_count != NULL)
        *out_count = 0U;
    if (ops == NULL || ops->read32 == NULL || ops->write32 == NULL ||
        device == NULL || out_count == NULL || (capacity != 0U && bars == NULL))
        return QM_ERR_INVALID;

    final_status = pci_read(ops, config_context, device->address, 0x04U,
                            &command_status);
    if (final_status != QM_OK)
        return final_status;
    saved_command = (uint16_t)(command_status & 0xFFFFU);
    final_status = pci_write(ops, config_context, device->address, 0x04U,
                             (uint32_t)(saved_command & (uint16_t)~0x0007U));
    if (final_status != QM_OK)
        return final_status;
    command_disabled = 1;

    switch (device->header_type & 0x7FU) {
    case PCI_HEADER_NORMAL: bar_limit = 6U; break;
    case PCI_HEADER_BRIDGE: bar_limit = 2U; break;
    case PCI_HEADER_CARDBUS: bar_limit = 1U; break;
    default:
        final_status = QM_ERR_NOT_SUPPORTED;
        bar_limit = 0U;
        break;
    }

    for (index = 0U; index < bar_limit; ++index) {
        uint16_t offset = (uint16_t)(PCI_BAR0_OFFSET + index * 4U);
        uint32_t original_low;
        uint32_t mask_low = 0U;
        uint32_t original_high = 0U;
        uint32_t mask_high = 0U;
        uint32_t type;
        qm_pci_bar_t bar;
        uint64_t mask;
        uint64_t base;
        uint64_t size;
        int restore_needed = 0;
        int is_64 = 0;
        qm_status_t status;

        status = pci_read(ops, config_context, device->address, offset,
                          &original_low);
        if (status != QM_OK) {
            final_status = status;
            break;
        }
        if ((original_low & 1U) != 0U) {
            status = pci_write(ops, config_context, device->address, offset,
                               0xFFFFFFFFU);
            if (status == QM_OK) {
                restore_needed = 1;
                status = pci_read(ops, config_context, device->address,
                                  offset, &mask_low);
            }
            if (status != QM_OK) {
                if (restore_needed) {
                    qm_status_t restore_status = pci_write(
                        ops, config_context, device->address, offset,
                        original_low);
                    if (restore_status != QM_OK)
                        status = restore_status;
                }
                final_status = status;
                break;
            }
            status = pci_write(ops, config_context, device->address, offset,
                               original_low);
            if (status != QM_OK) {
                final_status = status;
                break;
            }
            if (mask_low == 0U)
                continue;
            mask = (uint64_t)(mask_low & 0xFFFFFFFCU);
            size = ((uint64_t)~mask & 0xFFFFFFFFULL) + 1ULL;
            base = (uint64_t)(original_low & 0xFFFFFFFCU);
            bar.is_io = 1U;
        } else {
            type = (original_low >> 1) & 3U;
            is_64 = type == 2U;
            if (type == 1U || type == 3U) {
                final_status = QM_ERR_CORRUPT;
                break;
            }
            if (is_64 && index + 1U >= bar_limit) {
                final_status = QM_ERR_CORRUPT;
                break;
            }
            if (is_64) {
                status = pci_read(ops, config_context, device->address,
                                  (uint16_t)(offset + 4U), &original_high);
                if (status != QM_OK) {
                    final_status = status;
                    break;
                }
            }
            status = pci_write(ops, config_context, device->address, offset,
                               0xFFFFFFFFU);
            if (status == QM_OK) {
                restore_needed = 1;
                if (is_64)
                    status = pci_write(ops, config_context, device->address,
                                       (uint16_t)(offset + 4U), 0xFFFFFFFFU);
            }
            if (status == QM_OK)
                status = pci_read(ops, config_context, device->address,
                                  offset, &mask_low);
            if (status == QM_OK && is_64)
                status = pci_read(ops, config_context, device->address,
                                  (uint16_t)(offset + 4U), &mask_high);
            if (is_64) {
                qm_status_t restore_high = pci_write(
                    ops, config_context, device->address,
                    (uint16_t)(offset + 4U), original_high);
                if (status == QM_OK && restore_high != QM_OK)
                    status = restore_high;
            }
            if (restore_needed) {
                qm_status_t restore_low = pci_write(
                    ops, config_context, device->address, offset,
                    original_low);
                if (status == QM_OK && restore_low != QM_OK)
                    status = restore_low;
            }
            if (status != QM_OK) {
                final_status = status;
                break;
            }
            if (mask_low == 0U && mask_high == 0U)
                continue;
            mask = is_64 ? (((uint64_t)mask_high << 32) |
                            (uint64_t)(mask_low & 0xFFFFFFF0U)) :
                           (uint64_t)(mask_low & 0xFFFFFFF0U);
            size = is_64 ? (~mask + 1ULL) :
                   ((uint64_t)(~(uint32_t)mask) + 1ULL);
            base = is_64 ? (((uint64_t)original_high << 32) |
                            (uint64_t)(original_low & 0xFFFFFFF0U)) :
                           (uint64_t)(original_low & 0xFFFFFFF0U);
            bar.is_io = 0U;
        }

        if (size == 0U || (size & (size - 1U)) != 0U) {
            if (mask_low == 0U)
                continue;
            final_status = QM_ERR_CORRUPT;
            break;
        }
        if (base != 0U && (base & (size - 1U)) != 0U) {
            final_status = QM_ERR_ALIGNMENT;
            break;
        }
        if (base != 0U && UINT64_MAX - base < size - 1U) {
            final_status = QM_ERR_OVERFLOW;
            break;
        }
        bar.index = (uint8_t)index;
        bar.is_64_bit = is_64 ? 1U : 0U;
        bar.prefetchable = (!bar.is_io && (original_low & 8U) != 0U) ? 1U : 0U;
        bar.base = base;
        bar.size = size;
        if (count < capacity)
            bars[count] = bar;
        ++count;
        if (is_64)
            ++index;
    }

    if (command_disabled) {
        qm_status_t restore_status = pci_write(
            ops, config_context, device->address, 0x04U,
            (uint32_t)saved_command);
        if (restore_status != QM_OK && final_status == QM_OK)
            final_status = restore_status;
    }
    *out_count = count;
    if (final_status != QM_OK)
        return final_status;
    return count > capacity ? QM_ERR_NO_SPACE : QM_OK;
}

static int pci_name_equal(const char *left, const char *right)
{
    size_t i = 0U;
    if (left == NULL || right == NULL)
        return 0;
    while (left[i] != '\0' && right[i] != '\0') {
        if (left[i] != right[i])
            return 0;
        ++i;
    }
    return left[i] == right[i];
}

qm_status_t qm_pci_driver_register(const qm_pci_driver_t *driver)
{
    uint32_t i;
    uint32_t free_index = QM_PCI_MAX_DRIVERS;
    uintptr_t flags;

    if (driver == NULL || driver->name == NULL || driver->name[0] == '\0' ||
        driver->ids == NULL || driver->id_count == 0U || driver->probe == NULL)
        return QM_ERR_INVALID;
    flags = qm_spin_lock_irqsave(&g_pci_registry_lock);
    for (i = 0U; i < QM_PCI_MAX_DRIVERS; ++i) {
        if (g_pci_drivers[i] == driver) {
            qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
            return QM_ERR_EXISTS;
        }
        if (g_pci_drivers[i] != NULL &&
            pci_name_equal(g_pci_drivers[i]->name, driver->name)) {
            qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
            return QM_ERR_EXISTS;
        }
        if (g_pci_drivers[i] == NULL && free_index == QM_PCI_MAX_DRIVERS)
            free_index = i;
    }
    if (free_index == QM_PCI_MAX_DRIVERS) {
        qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
        return QM_ERR_NO_SPACE;
    }
    g_pci_drivers[free_index] = driver;
    qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
    return QM_OK;
}

static int pci_driver_matches(const qm_pci_driver_t *driver,
                              const qm_pci_device_t *device)
{
    uint32_t i;
    for (i = 0U; i < driver->id_count; ++i) {
        const qm_pci_id_t *id = &driver->ids[i];
        if ((id->vendor_id == QM_PCI_ANY_ID ||
             id->vendor_id == device->vendor_id) &&
            (id->device_id == QM_PCI_ANY_ID ||
             id->device_id == device->device_id) &&
            (id->class_code == QM_PCI_ANY_CLASS ||
             id->class_code == device->class_code) &&
            (id->subclass == QM_PCI_ANY_CLASS ||
             id->subclass == device->subclass) &&
            (id->programming_interface == QM_PCI_ANY_CLASS ||
             id->programming_interface == device->programming_interface))
            return 1;
    }
    return 0;
}

static int pci_address_equal(qm_pci_address_t left, qm_pci_address_t right)
{
    return left.bus == right.bus && left.device == right.device &&
           left.function == right.function;
}

qm_status_t qm_pci_driver_bind_device(const qm_pci_device_t *device)
{
    const qm_pci_driver_t *drivers[QM_PCI_MAX_DRIVERS];
    uint32_t driver_count = 0U;
    uint32_t i;
    uint32_t binding_index = QM_PCI_MAX_BINDINGS;
    uintptr_t flags;
    qm_status_t final_status = QM_ERR_NOT_FOUND;

    if (device == NULL || device->address.device >= QM_PCI_MAX_DEVICE ||
        device->address.function >= QM_PCI_MAX_FUNCTION)
        return QM_ERR_INVALID;
    flags = qm_spin_lock_irqsave(&g_pci_registry_lock);
    for (i = 0U; i < QM_PCI_MAX_BINDINGS; ++i) {
        if (g_pci_bindings[i].used &&
            pci_address_equal(g_pci_bindings[i].address, device->address)) {
            qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
            return g_pci_bindings[i].probing ? QM_ERR_BUSY : QM_ERR_EXISTS;
        }
        if (!g_pci_bindings[i].used && binding_index == QM_PCI_MAX_BINDINGS)
            binding_index = i;
    }
    if (binding_index == QM_PCI_MAX_BINDINGS) {
        qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
        return QM_ERR_NO_SPACE;
    }
    for (i = 0U; i < QM_PCI_MAX_DRIVERS; ++i) {
        if (g_pci_drivers[i] != NULL)
            drivers[driver_count++] = g_pci_drivers[i];
    }
    g_pci_bindings[binding_index].used = QM_TRUE;
    g_pci_bindings[binding_index].probing = QM_TRUE;
    g_pci_bindings[binding_index].address = device->address;
    g_pci_bindings[binding_index].device = *device;
    g_pci_bindings[binding_index].driver = NULL;
    qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);

    for (i = 0U; i < driver_count; ++i) {
        qm_status_t status;
        if (!pci_driver_matches(drivers[i], device))
            continue;
        status = drivers[i]->probe(drivers[i]->context, device);
        if (status == QM_ERR_NOT_SUPPORTED)
            continue;
        if (status == QM_OK) {
            final_status = QM_OK;
            flags = qm_spin_lock_irqsave(&g_pci_registry_lock);
            g_pci_bindings[binding_index].driver = drivers[i];
            g_pci_bindings[binding_index].probing = QM_FALSE;
            qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
            return QM_OK;
        }
        final_status = status;
        break;
    }

    flags = qm_spin_lock_irqsave(&g_pci_registry_lock);
    g_pci_bindings[binding_index].used = QM_FALSE;
    g_pci_bindings[binding_index].probing = QM_FALSE;
    g_pci_bindings[binding_index].driver = NULL;
    qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
    return final_status;
}

qm_status_t qm_pci_driver_binding_name(qm_pci_address_t address,
                                        const char **out_name)
{
    uint32_t i;
    uintptr_t flags;
    if (out_name == NULL)
        return QM_ERR_INVALID;
    *out_name = NULL;
    flags = qm_spin_lock_irqsave(&g_pci_registry_lock);
    for (i = 0U; i < QM_PCI_MAX_BINDINGS; ++i) {
        if (g_pci_bindings[i].used &&
            pci_address_equal(g_pci_bindings[i].address, address)) {
            if (g_pci_bindings[i].probing) {
                qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
                return QM_ERR_BUSY;
            }
            if (g_pci_bindings[i].driver == NULL) {
                qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
                return QM_ERR_NOT_FOUND;
            }
            *out_name = g_pci_bindings[i].driver->name;
            qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
            return QM_OK;
        }
    }
    qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
    return QM_ERR_NOT_FOUND;
}

qm_status_t qm_pci_driver_unbind_device(qm_pci_address_t address)
{
    const qm_pci_driver_t *driver = NULL;
    qm_pci_device_t device;
    uint32_t i;
    uintptr_t flags = qm_spin_lock_irqsave(&g_pci_registry_lock);
    for (i = 0U; i < QM_PCI_MAX_BINDINGS; ++i) {
        if (g_pci_bindings[i].used &&
            pci_address_equal(g_pci_bindings[i].address, address)) {
            if (g_pci_bindings[i].probing) {
                qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
                return QM_ERR_BUSY;
            }
            driver = g_pci_bindings[i].driver;
            device = g_pci_bindings[i].device;
            g_pci_bindings[i].probing = QM_TRUE;
            break;
        }
    }
    if (driver == NULL) {
        qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);

    if (driver->remove != NULL)
        driver->remove(driver->context, &device);

    flags = qm_spin_lock_irqsave(&g_pci_registry_lock);
    for (i = 0U; i < QM_PCI_MAX_BINDINGS; ++i) {
        if (g_pci_bindings[i].used &&
            pci_address_equal(g_pci_bindings[i].address, address)) {
            g_pci_bindings[i].used = QM_FALSE;
            g_pci_bindings[i].probing = QM_FALSE;
            g_pci_bindings[i].driver = NULL;
            g_pci_bindings[i].device.vendor_id = 0U;
            g_pci_bindings[i].device.device_id = 0U;
            break;
        }
    }
    qm_spin_unlock_irqrestore(&g_pci_registry_lock, flags);
    return QM_OK;
}

qm_status_t qm_pci_bind_registered_visit(void *context,
                                          const qm_pci_device_t *device)
{
    qm_status_t status;
    (void)context;
    status = qm_pci_driver_bind_device(device);
    return (status == QM_ERR_NOT_FOUND || status == QM_ERR_EXISTS) ?
           QM_OK : status;
}

qm_status_t qm_pci_enumerate_hardware(qm_pci_visit_fn visit,
                                      void *visit_context,
                                      uint32_t *out_device_count)
{
    static const qm_pci_config_ops_t ops = {
        pci_read_config_hardware,
        pci_write_config_hardware
    };
    return qm_pci_enumerate(&ops, NULL, visit, visit_context,
                            out_device_count);
}
