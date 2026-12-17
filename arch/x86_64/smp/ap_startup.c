#include "ap_startup.h"

/*
 * Optional scheduler hooks.  They are part of the kernel scheduler, which is
 * not linked into the AP startup host test and is compiled out of single-core
 * builds, so they are resolved weakly.
 */
extern int task_smp_scheduler_enabled(void) __attribute__((weak));
extern qm_smp_cpu_local_t *qm_smp_cpu_local_by_index(uint32_t logical_id)
    __attribute__((weak));
extern int task_start_ap_scheduler(uint32_t cpu_id) __attribute__((weak));
extern int task_smp_scheduler_ready(void) __attribute__((weak));
#include "../apic/lapic.h"
#include "../cpu/descriptor_tables.h"
#include "../idt/idt.h"
#include <stddef.h>

#define QM_AP_PARAMS_SIZE 128U
#define QM_AP_SPURIOUS_VECTOR 0xFFU

_Static_assert(offsetof(qm_ap_startup_params_t, cr3) == 16U,
               "AP trampoline CR3 parameter offset changed");
_Static_assert(offsetof(qm_ap_startup_params_t, ap_entry) == 32U,
               "AP trampoline entry parameter offset changed");
_Static_assert(offsetof(qm_ap_startup_params_t, boot_stack_top) == 56U,
               "AP trampoline stack parameter offset changed");
_Static_assert(sizeof(qm_ap_startup_params_t) == QM_AP_PARAMS_SIZE,
               "AP startup parameter page layout changed");

static qm_lapic_t g_ap_lapics[QM_SMP_MAX_CPUS];

static void qm_ap_halt(void)
{
    for (;;) __asm__ volatile("cli; hlt" ::: "memory");
}

extern uint8_t qm_ap_trampoline_start[];
extern uint8_t qm_ap_trampoline_end[];

void qm_ap_trampoline_entry(qm_ap_startup_params_t *params)
{
    qm_status_t status;
    uint32_t logical_id;
    uint32_t apic_id;

    if (qm_ap_startup_params_validate(params) != QM_OK)
        for (;;) __asm__ volatile("cli; hlt" ::: "memory");

    /*
     * The BSP reuses one parameter page for every AP it starts, so the fields
     * are only stable until the next AP is released.  Snapshot them here: an AP
     * that parks waiting for the scheduler would otherwise read the last id the
     * BSP wrote (with -smp 4 every AP claimed logical id 3).
     */
    logical_id = params->logical_id;
    apic_id = params->apic_id;

    status = qm_smp_cpu_local_register(
        logical_id, apic_id, 0,
        params->boot_stack_top,
        params->rsp0);
    if (status != QM_OK)
        qm_ap_halt();

    status = qm_x86_64_cpu_descriptor_tables_init(
        logical_id, params->rsp0);
    if (status != QM_OK)
        qm_ap_halt();

    if (!idt_load_current())
        qm_ap_halt();

    status = qm_lapic_init_current_cpu(
        &g_ap_lapics[logical_id],
        (volatile uint32_t *)(uintptr_t)QM_LAPIC_MMIO_VIRTUAL_BASE,
        params->lapic_physical_base, QM_AP_SPURIOUS_VECTOR);
    if (status != QM_OK ||
        qm_lapic_current_id(&g_ap_lapics[logical_id]) !=
            apic_id)
        qm_ap_halt();

    status = qm_lapic_timer_start_periodic(
        &g_ap_lapics[logical_id], QM_LAPIC_TIMER_VECTOR,
        QM_LAPIC_TIMER_INITIAL_COUNT);
    if (status != QM_OK)
        qm_ap_halt();

    status = qm_smp_cpu_local_set_online(logical_id, 1);
    if (status != QM_OK)
        qm_ap_halt();

    /* Publish the AP before it can leave this function for the scheduler. */
    __atomic_store_n(&params->ap_started, logical_id + 1U,
                     __ATOMIC_RELEASE);

    if (task_smp_scheduler_enabled != 0 && task_smp_scheduler_enabled() &&
        task_start_ap_scheduler != 0 && task_smp_scheduler_ready != 0) {
        /*
         * AP bring-up runs before task_init(), so the scheduler cannot accept
         * this CPU yet.  Wait for the BSP to arm AP scheduling in a resumable
         * state: the AP parks in "sti; hlt" and re-checks after every wakeup
         * (its own LAPIC timer keeps firing), so a slow BSP can never strand
         * this CPU in a plain idle loop and no timeout can permanently lose the
         * chance to enter the scheduler.
         */
        while (!task_smp_scheduler_ready())
            __asm__ volatile("sti; hlt" ::: "memory");
        if (task_start_ap_scheduler(logical_id) != 0)
            qm_ap_halt();
    }

    for (;;)
        __asm__ volatile("sti; hlt" ::: "memory");
}

qm_status_t qm_ap_send_fixed_ipi(uint32_t logical_id, uint8_t vector)
{
    qm_smp_cpu_local_t *target;

    if (qm_smp_cpu_local_by_index == NULL)
        return QM_ERR_NOT_SUPPORTED;
    target = qm_smp_cpu_local_by_index(logical_id);
    qm_smp_cpu_local_t *self = qm_smp_cpu_local_current();
    qm_lapic_t *sender = NULL;

    if (target == NULL)
        return QM_ERR_INVALID;
    if (self != NULL && self->logical_id != 0U &&
        self->logical_id < QM_SMP_MAX_CPUS)
        sender = &g_ap_lapics[self->logical_id];
    else if (qm_ap_bsp_lapic != NULL)
        sender = qm_ap_bsp_lapic();
    if (sender == NULL)
        return QM_ERR_NOT_SUPPORTED;
    return qm_lapic_send_ipi(sender, (uint8_t)target->apic_id, vector,
                             QM_LAPIC_IPI_FIXED, QM_LAPIC_IPI_TIMEOUT_POLLS);
}

void qm_ap_lapic_timer_interrupt(void)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_current();

    if (cpu != NULL && cpu->logical_id != 0U &&
        cpu->logical_id < QM_SMP_MAX_CPUS) {
        if (qm_lapic_eoi(&g_ap_lapics[cpu->logical_id]) == QM_OK) {
            (void)qm_smp_cpu_local_lapic_timer_eoi(cpu->logical_id);
            (void)qm_smp_cpu_local_tick(cpu->logical_id);
        }
        return;
    }

    (void)qm_lapic_eoi_current_cpu();
}

void qm_ap_lapic_test_ipi_interrupt(void)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_current();
    uint32_t target_apic_id;
    qm_status_t status;

    if (cpu == NULL) {
        (void)qm_lapic_eoi_current_cpu();
        return;
    }

    (void)qm_smp_cpu_local_note_ipi(cpu->logical_id);
    status = qm_lapic_eoi_current_cpu();
    if (status != QM_OK)
        return;
    (void)qm_smp_cpu_local_note_ipi_eoi(cpu->logical_id);

    if (cpu->logical_id == 0U ||
        cpu->logical_id >= QM_SMP_MAX_CPUS)
        return;
    status = qm_smp_cpu_local_take_test_ipi(cpu->logical_id,
                                            &target_apic_id);
    if (status != QM_OK)
        return;
    status = qm_lapic_send_ipi(
        &g_ap_lapics[cpu->logical_id], (uint8_t)target_apic_id,
        QM_LAPIC_SMP_TEST_VECTOR, QM_LAPIC_IPI_FIXED,
        QM_LAPIC_IPI_TIMEOUT_POLLS);
    (void)qm_smp_cpu_local_complete_test_ipi(cpu->logical_id, status);
}

qm_status_t qm_ap_startup_params_init(qm_ap_startup_params_t *params,
                                      uint32_t logical_id,
                                      uint32_t apic_id,
                                      uint64_t cr3,
                                      uint64_t boot_stack_top,
                                      uint64_t rsp0,
                                      uint64_t lapic_physical_base,
                                      uint64_t ap_entry)
{
    if (params == NULL || logical_id >= QM_SMP_MAX_CPUS ||
        cr3 == 0U || (cr3 & 0xFFFU) != 0U ||
        boot_stack_top == 0U || (boot_stack_top & 0xFU) != 0U ||
        rsp0 == 0U || (rsp0 & 0xFU) != 0U ||
        lapic_physical_base == 0U ||
        (lapic_physical_base & 0xFFFU) != 0U ||
        ap_entry == 0U)
        return QM_ERR_INVALID;
    {
        volatile uint8_t *bytes = (volatile uint8_t *)params;
        uint32_t i;
        for (i = 0U; i < sizeof(*params); ++i)
            bytes[i] = 0U;
    }
    params->magic = QM_AP_STARTUP_PARAMS_MAGIC;
    params->logical_id = logical_id;
    params->apic_id = apic_id;
    params->cr3 = cr3;
    params->rsp0 = rsp0;
    params->ap_entry = ap_entry;
    params->bsp_ready = 1U;
    params->boot_stack_top = boot_stack_top;
    params->lapic_physical_base = lapic_physical_base;
    return QM_OK;
}

qm_status_t qm_ap_startup_params_validate(
    const qm_ap_startup_params_t *params)
{
    if (params == NULL)
        return QM_ERR_INVALID;
    if (params->magic != QM_AP_STARTUP_PARAMS_MAGIC)
        return QM_ERR_CORRUPT;
    if (params->logical_id >= QM_SMP_MAX_CPUS)
        return QM_ERR_RANGE;
    if (params->cr3 == 0U || (params->cr3 & 0xFFFU) != 0U ||
        params->boot_stack_top == 0U ||
        (params->boot_stack_top & 0xFU) != 0U ||
        params->rsp0 == 0U || (params->rsp0 & 0xFU) != 0U ||
        params->lapic_physical_base == 0U ||
        (params->lapic_physical_base & 0xFFFU) != 0U ||
        params->ap_entry == 0U)
        return QM_ERR_INVALID;
    if (params->bsp_ready == 0U)
        return QM_ERR_STATE;
    return QM_OK;
}

qm_status_t qm_ap_startup_layout_validate(void)
{
    if (QM_AP_STARTUP_PARAMS_PHYSICAL_BASE >=
        QM_AP_TRAMPOLINE_PHYSICAL_BASE)
        return QM_ERR_INVALID;
    if (QM_AP_STARTUP_PARAMS_PHYSICAL_BASE + 0x1000ULL >
        QM_AP_TRAMPOLINE_PHYSICAL_BASE)
        return QM_ERR_INVALID;
    if (QM_AP_TRAMPOLINE_PHYSICAL_BASE >= (1ULL << 20))
        return QM_ERR_RANGE;
    if (QM_AP_TRAMPOLINE_PHYSICAL_BASE / 4096ULL !=
        QM_AP_STARTUP_VECTOR)
        return QM_ERR_INVALID;
    if (sizeof(qm_ap_startup_params_t) > QM_AP_PARAMS_SIZE)
        return QM_ERR_NO_SPACE;
    return QM_OK;
}

qm_status_t qm_ap_startup_install(
    volatile uint8_t *params_page,
    volatile uint8_t *trampoline_page,
    const qm_ap_startup_params_t *params,
    const uint8_t *trampoline_code,
    uint32_t trampoline_size)
{
    uint32_t i;

    if (params_page == NULL || trampoline_page == NULL ||
        params == NULL || trampoline_code == NULL ||
        trampoline_size == 0U)
        return QM_ERR_INVALID;
    if (qm_ap_startup_params_validate(params) != QM_OK)
        return QM_ERR_INVALID;
    if (trampoline_size > 4096U)
        return QM_ERR_NO_SPACE;

    for (i = 0U; i < 4096U; ++i) {
        params_page[i] = 0U;
        trampoline_page[i] = 0U;
    }
    {
        const uint8_t *source = (const uint8_t *)params;
        uint32_t i;
        for (i = 0U; i < sizeof(*params); ++i)
            params_page[i] = source[i];
        for (i = 0U; i < trampoline_size; ++i)
            trampoline_page[i] = trampoline_code[i];
    }
    __atomic_thread_fence(__ATOMIC_RELEASE);
    return QM_OK;
}

uint32_t qm_ap_startup_trampoline_vector(void)
{
    return QM_AP_STARTUP_VECTOR;
}

qm_status_t qm_ap_startup_one(const qm_ap_startup_ops_t *ops,
                              void *context,
                              uint8_t apic_id,
                              uint8_t startup_vector,
                              uint32_t poll_limit)
{
    uint32_t poll;
    qm_status_t status;

    if (ops == NULL || ops->send_ipi == NULL || ops->deassert_init == NULL ||
        ops->is_online == NULL || ops->delay_us == NULL ||
        startup_vector == 0U)
        return QM_ERR_INVALID;
    if (poll_limit == 0U)
        return QM_ERR_RANGE;

    status = ops->send_ipi(context, apic_id, 0U,
                           QM_LAPIC_IPI_INIT);
    if (status != QM_OK)
        return status;
    ops->delay_us(context, 10000U);

    status = ops->deassert_init(context, apic_id);
    if (status != QM_OK)
        return status;
    ops->delay_us(context, 200U);

    status = ops->send_ipi(context, apic_id, startup_vector,
                           QM_LAPIC_IPI_STARTUP);
    if (status != QM_OK)
        return status;
    ops->delay_us(context, 200U);
    for (poll = 0U; poll < poll_limit; ++poll) {
        if (ops->is_online(context, apic_id))
            return QM_OK;
        ops->delay_us(context, 1000U);
    }

    status = ops->send_ipi(context, apic_id, startup_vector,
                           QM_LAPIC_IPI_STARTUP);
    if (status != QM_OK)
        return status;
    ops->delay_us(context, 200U);
    for (poll = 0U; poll < poll_limit; ++poll) {
        if (ops->is_online(context, apic_id))
            return QM_OK;
        ops->delay_us(context, 1000U);
    }
    return QM_ERR_TIMEOUT;
}
