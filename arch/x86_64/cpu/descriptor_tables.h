#ifndef QMJY_X86_64_DESCRIPTOR_TABLES_H
#define QMJY_X86_64_DESCRIPTOR_TABLES_H

#include <stdint.h>
#include "qmjy/error.h"
#include "qmjy/smp.h"

qm_status_t qm_x86_64_tss_descriptor_encode(uint64_t base,
                                             uint32_t limit,
                                             uint64_t *low,
                                             uint64_t *high);
uint64_t qm_x86_64_cpu_boot_stack_top(uint32_t logical_id);
uint64_t qm_x86_64_cpu_interrupt_stack_top(uint32_t logical_id);
/* Must run on the CPU identified by logical_id; loads that CPU's GDT/TR. */
qm_status_t qm_x86_64_cpu_descriptor_tables_init(uint32_t logical_id,
                                                  uint64_t rsp0);
void qm_x86_64_tss_set_rsp0(uint64_t rsp0);

#endif
