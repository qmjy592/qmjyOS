#include "descriptor_tables.h"

#include <stddef.h>

#define QM_X86_64_KERNEL_STACK_SIZE 16384U
#define QM_X86_64_TSS_SELECTOR 0x28U

struct qm_x86_64_tss {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

struct qm_x86_64_gdtr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static uint8_t g_kernel_stacks[QM_SMP_MAX_CPUS][QM_X86_64_KERNEL_STACK_SIZE]
    __attribute__((aligned(16)));
static uint8_t g_interrupt_stacks[QM_SMP_MAX_CPUS][QM_X86_64_KERNEL_STACK_SIZE]
    __attribute__((aligned(16)));
static struct qm_x86_64_tss g_tss[QM_SMP_MAX_CPUS];
static uint64_t g_gdt[QM_SMP_MAX_CPUS][7];

extern void gdt_load_and_reload_cs(const void *gdtr);

qm_status_t qm_x86_64_tss_descriptor_encode(uint64_t base,
                                             uint32_t limit,
                                             uint64_t *low,
                                             uint64_t *high)
{
    uint64_t descriptor_low;

    if (low == NULL || high == NULL || limit > 0xFFFFFU)
        return QM_ERR_INVALID;

    descriptor_low = (uint64_t)(limit & 0xFFFFU) |
        ((base & 0xFFFFFFULL) << 16) |
        (0x89ULL << 40) |
        (((uint64_t)(limit >> 16) & 0x0FULL) << 48) |
        (((base >> 24) & 0xFFULL) << 56);
    *low = descriptor_low;
    *high = base >> 32;
    return QM_OK;
}

uint64_t qm_x86_64_cpu_boot_stack_top(uint32_t logical_id)
{
    uintptr_t top;

    if (logical_id >= QM_SMP_MAX_CPUS)
        return 0;
    top = (uintptr_t)&g_kernel_stacks[logical_id][QM_X86_64_KERNEL_STACK_SIZE];
    return (uint64_t)(top & ~(uintptr_t)0xFULL);
}

uint64_t qm_x86_64_cpu_interrupt_stack_top(uint32_t logical_id)
{
    uintptr_t top;

    if (logical_id >= QM_SMP_MAX_CPUS)
        return 0;
    top = (uintptr_t)&g_interrupt_stacks[logical_id][QM_X86_64_KERNEL_STACK_SIZE];
    return (uint64_t)(top & ~(uintptr_t)0xFULL);
}

qm_status_t qm_x86_64_cpu_descriptor_tables_init(uint32_t logical_id,
                                                  uint64_t rsp0)
{
    struct qm_x86_64_tss *tss;
    struct qm_x86_64_gdtr gdtr;
    qm_smp_cpu_local_t *cpu;
    uint64_t *gdt;
    uint64_t tss_low;
    uint64_t tss_high;
    qm_status_t status;

    if (logical_id >= QM_SMP_MAX_CPUS || rsp0 == 0U || (rsp0 & 0xFULL) != 0U)
        return QM_ERR_INVALID;
    cpu = qm_smp_cpu_local_current();
    if (cpu == NULL || cpu->logical_id != logical_id)
        return QM_ERR_STATE;

    tss = &g_tss[logical_id];
    gdt = g_gdt[logical_id];
    {
        uint8_t *bytes = (uint8_t *)tss;
        size_t i;
        for (i = 0; i < sizeof(*tss); ++i)
            bytes[i] = 0;
    }
    tss->rsp0 = rsp0;
    tss->iomap_base = (uint16_t)sizeof(*tss);

    gdt[0] = 0;
    gdt[1] = 0x00AF9A000000FFFFULL;
    gdt[2] = 0x00CF92000000FFFFULL;
    gdt[3] = 0x00CFF2000000FFFFULL;
    gdt[4] = 0x00AFFA000000FFFFULL;

    status = qm_x86_64_tss_descriptor_encode(
        (uint64_t)(uintptr_t)tss, (uint32_t)sizeof(*tss) - 1U,
        &tss_low, &tss_high);
    if (status != QM_OK)
        return status;
    gdt[5] = tss_low;
    gdt[6] = tss_high;

    gdtr.limit = (uint16_t)(7U * sizeof(uint64_t) - 1U);
    gdtr.base = (uint64_t)(uintptr_t)gdt;
    gdt_load_and_reload_cs(&gdtr);
    __asm__ volatile("ltr %0" :: "r"((uint16_t)QM_X86_64_TSS_SELECTOR));
    return QM_OK;
}

void qm_x86_64_tss_set_rsp0(uint64_t rsp0)
{
    qm_smp_cpu_local_t *cpu;

    if (rsp0 == 0U || (rsp0 & 0xFULL) != 0U)
        return;
    cpu = qm_smp_cpu_local_current();
    if (cpu == NULL || cpu->logical_id >= QM_SMP_MAX_CPUS ||
        !__atomic_load_n(&cpu->registered, __ATOMIC_ACQUIRE))
        return;
    g_tss[cpu->logical_id].rsp0 = rsp0;
}
