#ifndef QMJY_PCI_MMIO_H
#define QMJY_PCI_MMIO_H

/*
 * PCI BAR to MMIO mapping.
 *
 * qm_pci_probe_bars() discovers BAR sizes and restores the original BARs; this
 * layer turns an assigned memory BAR into a kernel-usable mapping and keeps
 * track of what is currently mapped so drivers can release it again.
 */

#include <stdint.h>
#include <stddef.h>
#include "qmjy/error.h"
#include "qmjy/pci.h"
#include "qmjy/spinlock.h"

#define QM_PCI_MMIO_MAX_MAPPINGS 32U
#define QM_PCI_MMIO_PAGE_SIZE 0x1000ULL

#define QM_PCI_MMIO_CACHE_UNCACHED 0x1U
#define QM_PCI_MMIO_WRITE_COMBINE 0x2U
#define QM_PCI_MMIO_CACHE_MASK (QM_PCI_MMIO_CACHE_UNCACHED | \
                                QM_PCI_MMIO_WRITE_COMBINE)

typedef qm_status_t (*qm_pci_mmio_map_fn)(void *context, uint64_t physical,
                                          size_t size, uint32_t flags,
                                          volatile void **mapping);
typedef void (*qm_pci_mmio_unmap_fn)(void *context, volatile void *mapping,
                                     size_t size);

typedef struct qm_pci_mmio_ops {
    qm_pci_mmio_map_fn map;
    qm_pci_mmio_unmap_fn unmap;
} qm_pci_mmio_ops_t;

typedef struct qm_pci_mmio_region {
    volatile void *virtual_base;
    uint64_t physical_base;
    uint64_t size;
    uint32_t refcount;
    uint8_t address_bus;
    uint8_t address_device;
    uint8_t address_function;
    uint8_t bar_index;
    uint8_t in_use;
} qm_pci_mmio_region_t;

typedef struct qm_pci_mmio {
    qm_pci_mmio_ops_t ops;
    void *context;
    qm_spinlock_t lock;
    qm_pci_mmio_region_t regions[QM_PCI_MMIO_MAX_MAPPINGS];
} qm_pci_mmio_t;

qm_status_t qm_pci_mmio_init(qm_pci_mmio_t *mmio,
                             const qm_pci_mmio_ops_t *ops,
                             void *context);

/*
 * Maps one memory BAR.  The physical range is page aligned outwards, so the
 * reported mapping always starts at a page boundary and covers at least
 * bar->size bytes.  Mapping an already mapped device/bar increments a
 * reference count and returns the existing virtual base.
 */
qm_status_t qm_pci_mmio_map_bar(qm_pci_mmio_t *mmio,
                                const qm_pci_device_t *device,
                                const qm_pci_bar_t *bar,
                                uint32_t flags,
                                void **out_mapping);
qm_status_t qm_pci_mmio_unmap_bar(qm_pci_mmio_t *mmio,
                                  const qm_pci_device_t *device,
                                  const qm_pci_bar_t *bar);
uint32_t qm_pci_mmio_active_count(qm_pci_mmio_t *mmio);

#endif
