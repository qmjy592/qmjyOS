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
#define QM_PCI_RESOURCE_WINDOW_MAX 32U

#define QM_PCI_CLASS_BRIDGE 0x06U
#define QM_PCI_SUBCLASS_PCI_BRIDGE 0x04U
#define QM_PCI_CLASS_MASS_STORAGE 0x01U
#define QM_PCI_SUBCLASS_IDE 0x01U

#define QM_PCI_ANY_ID 0xFFFFU
#define QM_PCI_ANY_CLASS 0xFFU

#define QM_PCI_STATUS_CAPABILITIES 0x0010U
#define QM_PCI_CAPABILITY_MSI 0x05U
#define QM_PCI_CAPABILITY_MSIX 0x11U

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

typedef struct qm_pci_msi {
    uint16_t offset;
    uint16_t multi_capable;
    uint16_t data;
    uint32_t address_low;
    uint32_t address_high;
    uint8_t is_64_bit;
    uint8_t enabled;
} qm_pci_msi_t;

typedef struct qm_pci_msix {
    uint16_t offset;
    uint16_t table_size;
    uint32_t table_offset;
    uint32_t table_bar;
    uint32_t pending_offset;
    uint32_t pending_bar;
    uint8_t enabled;
} qm_pci_msix_t;

typedef enum qm_pci_resource_kind {
    QM_PCI_RESOURCE_IO = 1,
    QM_PCI_RESOURCE_MEM32 = 2,
    QM_PCI_RESOURCE_MEM64 = 3
} qm_pci_resource_kind_t;

typedef struct qm_pci_resource_window {
    qm_pci_resource_kind_t kind;
    uint64_t base;
    uint64_t size;
} qm_pci_resource_window_t;

typedef struct qm_pci_resource_allocator {
    qm_pci_resource_window_t reserved[QM_PCI_RESOURCE_WINDOW_MAX];
    uint32_t reserved_count;
} qm_pci_resource_allocator_t;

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

/* Walk PCI capabilities and return the capability offset for id. */
qm_status_t qm_pci_find_capability(const qm_pci_config_ops_t *ops,
                                   void *config_context,
                                   const qm_pci_device_t *device,
                                   uint8_t capability_id,
                                   uint16_t *out_offset);

/* Configure or disable legacy PCI MSI.  vector must be in 0x20..0xFF. */
qm_status_t qm_pci_msi_configure(const qm_pci_config_ops_t *ops,
                                 void *config_context,
                                 const qm_pci_device_t *device,
                                 uint8_t destination_apic_id,
                                 uint8_t vector,
                                 qm_pci_msi_t *out_msi);

/* Discover MSI-X table/PBA BAR offsets and enable or disable MSI-X. */
qm_status_t qm_pci_msix_configure(const qm_pci_config_ops_t *ops,
                                  void *config_context,
                                  const qm_pci_device_t *device,
                                  uint8_t enable,
                                  qm_pci_msix_t *out_msix);

void qm_pci_resource_allocator_init(qm_pci_resource_allocator_t *allocator);
qm_status_t qm_pci_resource_reserve(qm_pci_resource_allocator_t *allocator,
                                    qm_pci_resource_kind_t kind,
                                    uint64_t base,
                                    uint64_t size);
qm_status_t qm_pci_resource_allocate(qm_pci_resource_allocator_t *allocator,
                                     qm_pci_resource_kind_t kind,
                                     uint64_t search_base,
                                     uint64_t search_limit,
                                     uint64_t alignment,
                                     uint64_t size,
                                     uint64_t *out_base);
qm_status_t qm_pci_resource_release(qm_pci_resource_allocator_t *allocator,
                                    qm_pci_resource_kind_t kind,
                                    uint64_t base,
                                    uint64_t size);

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
