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
        uint32_t cpu_id = (cpu != 0) ? cpu->logical_id : 0U;
        /*
         * Acknowledge before anything else: a reschedule that ends in a switch
         * suspends this handler, and the LAPIC must not stay in-service.
         */
        (void)qm_lapic_eoi_current_cpu();
        (void)qm_sched_cpu_consume_resched(cpu_id);
        /*
         * Only a CPU that owns a scheduler loop may switch here.  An AP parked
         * in the trampoline wait loop has no current task and no run queue of
         * its own yet; it keeps the pending flag and picks the work up on its
         * first dispatch step instead of switching on an uninitialised context.
         */
        if (cpu != 0 && qm_sched_cpu_is_started(cpu_id))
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
