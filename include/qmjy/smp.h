#ifndef QMJY_SMP_H
#define QMJY_SMP_H

#include <stdint.h>
#include "qmjy/error.h"

#define QM_SMP_MAX_CPUS 16U

typedef struct qm_smp_cpu_local {
    uint32_t logical_id;
    uint32_t apic_id;
    volatile uint32_t registered;
    volatile uint32_t online;
    uint64_t boot_stack_top;
    uint64_t interrupt_stack_top;
    void *volatile current_task;
    volatile uint64_t timer_ticks;
    volatile uint32_t reschedule_pending;
    volatile uint32_t runnable_count;
} qm_smp_cpu_local_t;

void qm_smp_cpu_local_reset(void);
qm_status_t qm_smp_cpu_local_register(uint32_t logical_id,
                                      uint32_t apic_id,
                                      int online,
                                      uint64_t boot_stack_top,
                                      uint64_t interrupt_stack_top);
qm_status_t qm_smp_cpu_local_set_online(uint32_t logical_id, int online);
qm_smp_cpu_local_t *qm_smp_cpu_local_by_index(uint32_t logical_id);
qm_smp_cpu_local_t *qm_smp_cpu_local_by_apic_id(uint32_t apic_id);
qm_smp_cpu_local_t *qm_smp_cpu_local_current(void);
uint32_t qm_smp_cpu_local_online_count(void);
uint32_t qm_smp_apic_id_current(void);
qm_status_t qm_smp_cpu_local_set_task(uint32_t logical_id, void *task);
qm_status_t qm_smp_cpu_local_set_current_task(void *task);
qm_status_t qm_smp_cpu_local_tick(uint32_t logical_id);
qm_status_t qm_smp_cpu_local_get_ticks(uint32_t logical_id,
                                       uint64_t *ticks);
qm_status_t qm_smp_cpu_local_request_reschedule(uint32_t logical_id);
qm_status_t qm_smp_cpu_local_consume_reschedule(uint32_t logical_id);
qm_status_t qm_smp_cpu_local_add_runnable(uint32_t logical_id);
qm_status_t qm_smp_cpu_local_remove_runnable(uint32_t logical_id);

#endif
