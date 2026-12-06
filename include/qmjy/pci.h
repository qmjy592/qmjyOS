#ifndef QMJY_PCI_H
#define QMJY_PCI_H

#include <stdint.h>
#include "qmjy/error.h"
#include "qmjy/types.h"

#define QM_PCI_MAX_BUS 256U
#define QM_PCI_MAX_DEVICE 32U
#define QM_PCI_MAX_FUNCTION 8U
#define QM_PCI_CONFIG_SPACE_SIZE 256U
#define QM_PCI_MAX_BARS 6U
#define QM_PCI_MAX_DRIVERS 16U
#define QM_PCI_MAX_BINDINGS 128U
#define QM_PCI_MAX_BRIDGE_DEPTH 16U

#define QM_PCI_CLASS_BRIDGE 0x06U
#define QM_PCI_SUBCLASS_PCI_BRIDGE 0x04U
#define QM_PCI_CLASS_MASS_STORAGE 0x01U
#define QM_PCI_SUBCLASS_IDE 0x01U

#define QM_PCI_ANY_ID 0xFFFFU
#define QM_PCI_ANY_CLASS 0xFFU

typedef struct qm_pci_address {
    uint8_t bus;
    uint8_t device;
    uint8_t function;
} qm_pci_address_t;

typedef struct qm_pci_device {
    qm_pci_address_t address;
    uint16_t vendor_id;
    uint16_t device_id;
    uint16_t command;
    uint16_t status;
    uint8_t revision_id;
    uint8_t programming_interface;
    uint8_t subclass;
    uint8_t class_code;
    uint8_t header_type;
    uint8_t secondary_bus;
    uint8_t subordinate_bus;
} qm_pci_device_t;

typedef struct qm_pci_bar {
    uint8_t index;
    uint8_t is_io;
    uint8_t is_64_bit;
    uint8_t prefetchable;
    uint64_t base;
    uint64_t size;
} qm_pci_bar_t;

typedef struct qm_pci_id {
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t programming_interface;
} qm_pci_id_t;

typedef qm_status_t (*qm_pci_read32_fn)(void *context,
                                        qm_pci_address_t address,
                                        uint16_t offset,
                                        uint32_t *value);
typedef qm_status_t (*qm_pci_write32_fn)(void *context,
                                         qm_pci_address_t address,
                                         uint16_t offset,
                                         uint32_t value);
typedef qm_status_t (*qm_pci_visit_fn)(void *context,
                                       const qm_pci_device_t *device);
typedef qm_status_t (*qm_pci_driver_probe_fn)(void *context,
                                               const qm_pci_device_t *device);
typedef void (*qm_pci_driver_remove_fn)(void *context,
                                         const qm_pci_device_t *device);

typedef struct qm_pci_config_ops {
    qm_pci_read32_fn read32;
    qm_pci_write32_fn write32;
} qm_pci_config_ops_t;

typedef struct qm_pci_driver {
    const char *name;
    const qm_pci_id_t *ids;
    uint32_t id_count;
    qm_pci_driver_probe_fn probe;
    qm_pci_driver_remove_fn remove;
    void *context;
} qm_pci_driver_t;

/* Walks PCI bus 0 and follows validated PCI-to-PCI bridge secondary buses. */
qm_status_t qm_pci_enumerate(const qm_pci_config_ops_t *ops,
                             void *config_context,
                             qm_pci_visit_fn visit,
                             void *visit_context,
                             uint32_t *out_device_count);

/* Probes implemented BARs and restores every original BAR value on exit. */
qm_status_t qm_pci_probe_bars(const qm_pci_config_ops_t *ops,
                              void *config_context,
                              const qm_pci_device_t *device,
                              qm_pci_bar_t *bars,
                              uint32_t capacity,
                              uint32_t *out_count);

qm_status_t qm_pci_driver_register(const qm_pci_driver_t *driver);
qm_status_t qm_pci_driver_bind_device(const qm_pci_device_t *device);
qm_status_t qm_pci_driver_binding_name(qm_pci_address_t address,
                                        const char **out_name);
qm_status_t qm_pci_driver_unbind_device(qm_pci_address_t address);
qm_status_t qm_pci_bind_registered_visit(void *context,
                                          const qm_pci_device_t *device);

/* Uses x86 PCI configuration mechanism #1 (CF8/CFC) on bare metal. */
qm_status_t qm_pci_enumerate_hardware(qm_pci_visit_fn visit,
                                      void *visit_context,
                                      uint32_t *out_device_count);

#endif
