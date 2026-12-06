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
} qm_smp_cpu_local_t;

void qm_smp_cpu_local_reset(void);
qm_status_t qm_smp_cpu_local_register(uint32_t logical_id,
                                      uint32_t apic_id,
                                      int online,
                                      uint64_t boot_stack_top,
                                      uint64_t interrupt_stack_top);
qm_smp_cpu_local_t *qm_smp_cpu_local_by_index(uint32_t logical_id);
qm_smp_cpu_local_t *qm_smp_cpu_local_by_apic_id(uint32_t apic_id);
qm_smp_cpu_local_t *qm_smp_cpu_local_current(void);
uint32_t qm_smp_cpu_local_online_count(void);
uint32_t qm_smp_apic_id_current(void);
qm_status_t qm_smp_cpu_local_set_task(uint32_t logical_id, void *task);
qm_status_t qm_smp_cpu_local_set_current_task(void *task);
qm_status_t qm_smp_cpu_local_tick(uint32_t logical_id);

#endif
