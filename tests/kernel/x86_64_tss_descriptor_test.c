#include "arch/x86_64/cpu/descriptor_tables.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

qm_smp_cpu_local_t *qm_smp_cpu_local_current(void)
{
    return NULL;
}

void gdt_load_and_reload_cs(const void *gdtr)
{
    (void)gdtr;
}

int main(void)
{
    uint64_t low = 0;
    uint64_t high = 0;
    const uint64_t base = 0x123456789ABCDEF0ULL;
    const uint32_t limit = 0xABCDEU;

    assert(qm_x86_64_tss_descriptor_encode(base, limit, &low, &high) == QM_OK);
    assert((low & 0xFFFFU) == (limit & 0xFFFFU));
    assert(((low >> 16) & 0xFFFFFFU) == (base & 0xFFFFFFU));
    assert(((low >> 40) & 0xFFU) == 0x89U);
    assert(((low >> 48) & 0xFU) == ((limit >> 16) & 0xFU));
    assert(((low >> 56) & 0xFFU) == ((base >> 24) & 0xFFU));
    assert(high == (base >> 32));
    assert(qm_x86_64_tss_descriptor_encode(base, 0x100000U,
                                           &low, &high) == QM_ERR_INVALID);
    assert(qm_x86_64_tss_descriptor_encode(base, limit, NULL, &high) ==
           QM_ERR_INVALID);
    assert(qm_x86_64_cpu_boot_stack_top(QM_SMP_MAX_CPUS) == 0U);
    assert((qm_x86_64_cpu_boot_stack_top(0U) & 0xFULL) == 0U);
    assert(qm_x86_64_cpu_interrupt_stack_top(QM_SMP_MAX_CPUS) == 0U);
    assert((qm_x86_64_cpu_interrupt_stack_top(0U) & 0xFULL) == 0U);
    assert(qm_x86_64_cpu_interrupt_stack_top(0U) !=
           qm_x86_64_cpu_boot_stack_top(0U));
    assert(qm_x86_64_cpu_descriptor_tables_init(QM_SMP_MAX_CPUS, 0x1000U) ==
           QM_ERR_INVALID);
    assert(qm_x86_64_cpu_descriptor_tables_init(0U, 0x1001U) ==
           QM_ERR_INVALID);

    puts("x86_64 per-CPU TSS descriptor tests: PASS");
    return 0;
}
