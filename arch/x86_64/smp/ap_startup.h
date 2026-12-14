#ifndef QMJY_ARCH_X86_64_AP_STARTUP_H
#define QMJY_ARCH_X86_64_AP_STARTUP_H

#include <stdint.h>
#include "qmjy/error.h"

#define QM_AP_STARTUP_VECTOR_LIMIT 0x100U
#define QM_AP_STARTUP_POLL_LIMIT 100U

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

qm_status_t qm_ap_startup_one(const qm_ap_startup_ops_t *ops,
                              void *context,
                              uint8_t apic_id,
                              uint8_t startup_vector,
                              uint32_t poll_limit);

#endif
