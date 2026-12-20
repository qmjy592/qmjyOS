#ifndef QMJY_X86_64_LAPIC_H
#define QMJY_X86_64_LAPIC_H

#include <stddef.h>
#include <stdint.h>
#include "qmjy/error.h"

#define QM_LAPIC_MSR_BASE 0x1BU
#define QM_LAPIC_MSR_ENABLE (1ULL << 11)
#define QM_LAPIC_MSR_X2APIC (1ULL << 10)
#define QM_LAPIC_MSR_ADDRESS_MASK 0x0000000FFFFFF000ULL
#define QM_LAPIC_DEFAULT_PHYSICAL_BASE 0xFEE00000ULL
#define QM_LAPIC_MMIO_SIZE 0x400U
#define QM_LAPIC_MMIO_VIRTUAL_BASE 0x100000000ULL
#define QM_LAPIC_REG_ID 0x020U
#define QM_LAPIC_REG_VERSION 0x030U
#define QM_LAPIC_REG_TPR 0x080U
#define QM_LAPIC_REG_EOI 0x0B0U
#define QM_LAPIC_REG_SVR 0x0F0U
#define QM_LAPIC_REG_LVT_TIMER 0x320U
#define QM_LAPIC_REG_ICR_LOW 0x300U
#define QM_LAPIC_REG_ICR_HIGH 0x310U
#define QM_LAPIC_REG_TIMER_INITIAL 0x380U
#define QM_LAPIC_REG_TIMER_DIVIDE 0x3E0U
#define QM_LAPIC_SVR_ENABLE (1U << 8)
#define QM_LAPIC_TIMER_VECTOR 0x40U
#define QM_LAPIC_SMP_TEST_VECTOR 0xF1U
#define QM_LAPIC_RESCHED_VECTOR 0xF2U
#define QM_LAPIC_TIMER_PERIODIC (1U << 17)
#define QM_LAPIC_TIMER_MASKED (1U << 16)
#define QM_LAPIC_TIMER_DIVIDE_BY_16 0x3U
#define QM_LAPIC_TIMER_INITIAL_COUNT 1000000U
#define QM_LAPIC_ICR_DELIVERY_PENDING (1U << 12)
#define QM_LAPIC_ICR_LEVEL_ASSERT (1U << 14)
#define QM_LAPIC_ICR_TRIGGER_LEVEL (1U << 15)
#define QM_LAPIC_IPI_FIXED 0U
#define QM_LAPIC_IPI_LOWEST_PRIORITY 1U
#define QM_LAPIC_IPI_NMI 4U
#define QM_LAPIC_IPI_INIT 5U
#define QM_LAPIC_IPI_STARTUP 6U
#define QM_LAPIC_IPI_TIMEOUT_POLLS 1000000U

typedef qm_status_t (*qm_lapic_read_msr_fn)(void *context, uint32_t msr,
                                             uint64_t *value);
typedef qm_status_t (*qm_lapic_write_msr_fn)(void *context, uint32_t msr,
                                              uint64_t value);
typedef qm_status_t (*qm_lapic_map_fn)(void *context, uint64_t physical,
                                        size_t size,
                                        volatile uint32_t **mapping);

typedef struct qm_lapic_ops {
    qm_lapic_read_msr_fn read_msr;
    qm_lapic_write_msr_fn write_msr;
    qm_lapic_map_fn map_mmio;
} qm_lapic_ops_t;

typedef struct qm_lapic {
    volatile uint32_t *registers;
    uint64_t physical_base;
    uint32_t apic_id;
    uint32_t version;
    uint8_t initialized;
} qm_lapic_t;

/* map_mmio must return an uncached/device-memory mapping for the LAPIC page. */
qm_status_t qm_lapic_init(qm_lapic_t *lapic, const qm_lapic_ops_t *ops,
                          void *context, uint64_t physical_base,
                          uint8_t spurious_vector);
qm_status_t qm_lapic_init_current_cpu(qm_lapic_t *lapic,
                                      volatile uint32_t *registers,
                                      uint64_t physical_base,
                                      uint8_t spurious_vector);
qm_status_t qm_lapic_eoi(qm_lapic_t *lapic);
qm_status_t qm_lapic_eoi_current_cpu(void);
qm_status_t qm_lapic_set_task_priority(qm_lapic_t *lapic, uint8_t priority);
qm_status_t qm_lapic_timer_start_periodic(qm_lapic_t *lapic, uint8_t vector,
                                          uint32_t initial_count);
qm_status_t qm_lapic_send_ipi(qm_lapic_t *lapic, uint8_t destination_apic_id,
                              uint8_t vector, uint8_t delivery_mode,
                              uint32_t poll_limit);
qm_status_t qm_lapic_send_init_deassert(qm_lapic_t *lapic,
                                        uint8_t destination_apic_id,
                                        uint32_t poll_limit);
uint32_t qm_lapic_current_id(const qm_lapic_t *lapic);

#endif
