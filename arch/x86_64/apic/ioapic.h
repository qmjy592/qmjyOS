#ifndef QMJY_X86_64_IOAPIC_H
#define QMJY_X86_64_IOAPIC_H

#include <stdint.h>
#include "qmjy/error.h"
#include "qmjy/spinlock.h"

#define QM_IOAPIC_REG_ID 0x00U
#define QM_IOAPIC_REG_VERSION 0x01U
#define QM_IOAPIC_REG_REDIR_BASE 0x10U
#define QM_IOAPIC_REDIR_MASK (1U << 16)
#define QM_IOAPIC_REDIR_ACTIVE_LOW (1U << 13)
#define QM_IOAPIC_REDIR_LEVEL (1U << 15)
#define QM_IOAPIC_ROUTE_ACTIVE_LOW (1U << 0)
#define QM_IOAPIC_ROUTE_LEVEL (1U << 1)
#define QM_IOAPIC_ROUTE_MASKED (1U << 2)
#define QM_IOAPIC_ROUTE_VALID_FLAGS (QM_IOAPIC_ROUTE_ACTIVE_LOW | \
                                     QM_IOAPIC_ROUTE_LEVEL | \
                                     QM_IOAPIC_ROUTE_MASKED)

typedef qm_status_t (*qm_ioapic_read_fn)(void *context, uint8_t reg,
                                          uint32_t *value);
typedef qm_status_t (*qm_ioapic_write_fn)(void *context, uint8_t reg,
                                           uint32_t value);

typedef struct qm_ioapic_ops {
    qm_ioapic_read_fn read;
    qm_ioapic_write_fn write;
} qm_ioapic_ops_t;

typedef struct qm_ioapic {
    qm_ioapic_ops_t ops;
    void *context;
    qm_spinlock_t lock;
    uint32_t gsi_base;
    uint32_t redirection_count;
    uint8_t id;
    uint8_t version;
    uint8_t initialized;
} qm_ioapic_t;

/* MMIO context is a volatile uint32_t * mapping of IOREGSEL/IOWIN. */
qm_status_t qm_ioapic_mmio_read(void *context, uint8_t reg, uint32_t *value);
qm_status_t qm_ioapic_mmio_write(void *context, uint8_t reg, uint32_t value);
extern const qm_ioapic_ops_t qm_ioapic_mmio_ops;

qm_status_t qm_ioapic_init(qm_ioapic_t *ioapic,
                           const qm_ioapic_ops_t *ops, void *context,
                           uint32_t gsi_base);
qm_status_t qm_ioapic_route_gsi(qm_ioapic_t *ioapic, uint32_t gsi,
                                uint8_t vector, uint8_t destination_apic_id,
                                uint32_t flags);
qm_status_t qm_ioapic_mask_gsi(qm_ioapic_t *ioapic, uint32_t gsi, int masked);

#endif
