#include "irq.h"
#include "pic.h"
#include "timer.h"
#include "task.h"
#include "qmjy/smp.h"
#include "sched_cpu.h"
#include "../apic/lapic.h"
#include "../smp/ap_startup.h"
#include <stdint.h>

void irq_handler(uint64_t irq_no, uint64_t interrupted_cs)
{
    if (irq_no == QM_LAPIC_TIMER_VECTOR) {
        qm_ap_lapic_timer_interrupt();
    } else if (irq_no == QM_LAPIC_SMP_TEST_VECTOR) {
        qm_ap_lapic_test_ipi_interrupt();
    } else if (irq_no == QM_LAPIC_RESCHED_VECTOR) {
        qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_current();
        (void)qm_lapic_eoi_current_cpu();
        if (cpu != 0)
            (void)qm_sched_cpu_consume_resched(cpu->logical_id);
        task_reschedule_point();
    } else if (irq_no == 32U) {
        qm_smp_cpu_local_t *cpu;
        timer_tick();
        cpu = qm_smp_cpu_local_current();
        if (cpu != 0)
            (void)qm_smp_cpu_local_tick(cpu->logical_id);
        /* Acknowledge the PIC before a context switch suspends this handler. */
        pic_send_eoi(0);
        if ((interrupted_cs & 3U) == 3U)
            task_preempt_timer_tick_from_cpl3();
        else
            task_preempt_timer_tick();
    } else if (irq_no == 33U) {
        pic_send_eoi(1);
    }
}
