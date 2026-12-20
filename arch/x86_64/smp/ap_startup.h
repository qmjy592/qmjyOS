#ifndef QMJY_ARCH_X86_64_AP_STARTUP_H
#define QMJY_ARCH_X86_64_AP_STARTUP_H

#include <stdint.h>
#include "qmjy/error.h"
#include "qmjy/smp.h"
#include "../apic/lapic.h"

#define QM_AP_STARTUP_VECTOR_LIMIT 0x100U
#define QM_AP_STARTUP_POLL_LIMIT 100U
#define QM_AP_TRAMPOLINE_PHYSICAL_BASE 0x8000ULL
#define QM_AP_STARTUP_PARAMS_PHYSICAL_BASE 0x7000ULL
#define QM_AP_STARTUP_PARAMS_MAGIC 0x514D4150U
#define QM_AP_STARTUP_VECTOR 0x08U

typedef struct qm_ap_startup_params {
    uint32_t magic;
    uint32_t logical_id;
    uint32_t apic_id;
    uint32_t reserved0;
    uint64_t cr3;
    uint64_t rsp0;
    uint64_t ap_entry;
    uint64_t ap_started;
    uint64_t bsp_ready;
    uint64_t boot_stack_top;
    uint64_t lapic_physical_base;
    uint8_t reserved[56];
} __attribute__((aligned(16))) qm_ap_startup_params_t;

typedef qm_status_t (*qm_ap_send_ipi_fn)(void *context,
                                         uint8_t destination_apic_id,
                                         uint8_t vector,
                                         uint8_t delivery_mode);
typedef qm_status_t (*qm_ap_deassert_init_fn)(void *context,
                                              uint8_t destination_apic_id);
typedef int (*qm_ap_online_fn)(void *context, uint8_t apic_id);
typedef void (*qm_ap_delay_us_fn)(void *context, uint32_t microseconds);

typedef struct qm_ap_startup_ops {
    qm_ap_send_ipi_fn send_ipi;
    qm_ap_deassert_init_fn deassert_init;
    qm_ap_online_fn is_online;
    qm_ap_delay_us_fn delay_us;
} qm_ap_startup_ops_t;

void qm_ap_trampoline_entry(qm_ap_startup_params_t *params);
void qm_ap_lapic_timer_interrupt(void);
void qm_ap_lapic_test_ipi_interrupt(void);

qm_status_t qm_ap_startup_one(const qm_ap_startup_ops_t *ops,
                              void *context,
                              uint8_t apic_id,
                              uint8_t startup_vector,
                              uint32_t poll_limit);
qm_status_t qm_ap_startup_params_init(qm_ap_startup_params_t *params,
                                      uint32_t logical_id,
                                      uint32_t apic_id,
                                      uint64_t cr3,
                                      uint64_t boot_stack_top,
                                      uint64_t rsp0,
                                      uint64_t lapic_physical_base,
                                      uint64_t ap_entry);
qm_status_t qm_ap_startup_params_validate(
    const qm_ap_startup_params_t *params);
qm_status_t qm_ap_startup_layout_validate(void);
qm_status_t qm_ap_startup_install(
    volatile uint8_t *params_page,
    volatile uint8_t *trampoline_page,
    const qm_ap_startup_params_t *params,
    const uint8_t *trampoline_code,
    uint32_t trampoline_size);
uint32_t qm_ap_startup_trampoline_vector(void);

/* Sends a fixed-delivery IPI to a logical CPU from the caller's own LAPIC. */
qm_status_t qm_ap_send_fixed_ipi(uint32_t logical_id, uint8_t vector);

/* Provided by the BSP bootstrap so APs can borrow its LAPIC for IPI sends. */
qm_lapic_t *qm_ap_bsp_lapic(void) __attribute__((weak));

#endif
