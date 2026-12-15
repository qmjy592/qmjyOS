#include "arch/x86_64/smp/ap_startup.h"
#include "arch/x86_64/apic/lapic.h"
#include "arch/x86_64/cpu/descriptor_tables.h"

#include <assert.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>

struct fake_ap {
    uint32_t sends;
    uint32_t delays;
    uint32_t delay_values[16];
    uint32_t online_checks;
    uint8_t online_apic;
    int fail_deassert;
};

qm_status_t qm_smp_cpu_local_register(uint32_t logical_id,
                                      uint32_t apic_id,
                                      int online,
                                      uint64_t boot_stack_top,
                                      uint64_t interrupt_stack_top)
{
    (void)logical_id;
    (void)apic_id;
    (void)online;
    (void)boot_stack_top;
    (void)interrupt_stack_top;
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_set_online(uint32_t logical_id, int online)
{
    (void)logical_id;
    (void)online;
    return QM_OK;
}

qm_status_t qm_x86_64_cpu_descriptor_tables_init(uint32_t logical_id,
                                                  uint64_t rsp0)
{
    (void)logical_id;
    (void)rsp0;
    return QM_OK;
}

int idt_load_current(void)
{
    return 1;
}

qm_status_t qm_lapic_init_current_cpu(qm_lapic_t *lapic,
                                      volatile uint32_t *registers,
                                      uint64_t physical_base,
                                      uint8_t spurious_vector)
{
    (void)registers;
    (void)physical_base;
    (void)spurious_vector;
    lapic->apic_id = 0x31U;
    return QM_OK;
}

uint32_t qm_lapic_current_id(const qm_lapic_t *lapic)
{
    return lapic->apic_id;
}

qm_status_t qm_lapic_timer_start_periodic(qm_lapic_t *lapic,
                                          uint8_t vector,
                                          uint32_t initial_count)
{
    (void)lapic;
    (void)vector;
    (void)initial_count;
    return QM_OK;
}

qm_status_t qm_lapic_eoi(qm_lapic_t *lapic)
{
    (void)lapic;
    return QM_OK;
}

qm_status_t qm_lapic_eoi_current_cpu(void)
{
    return QM_OK;
}

qm_status_t qm_lapic_send_ipi(qm_lapic_t *lapic,
                              uint8_t destination_apic_id,
                              uint8_t vector, uint8_t delivery_mode,
                              uint32_t poll_limit)
{
    (void)lapic;
    (void)destination_apic_id;
    (void)vector;
    (void)delivery_mode;
    (void)poll_limit;
    return QM_OK;
}

qm_smp_cpu_local_t *qm_smp_cpu_local_current(void)
{
    return NULL;
}

qm_status_t qm_smp_cpu_local_tick(uint32_t logical_id)
{
    (void)logical_id;
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_lapic_timer_eoi(uint32_t logical_id)
{
    (void)logical_id;
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_note_ipi(uint32_t logical_id)
{
    (void)logical_id;
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_note_ipi_eoi(uint32_t logical_id)
{
    (void)logical_id;
    return QM_OK;
}

qm_status_t qm_smp_cpu_local_take_test_ipi(uint32_t logical_id,
                                           uint32_t *target_apic_id)
{
    (void)logical_id;
    (void)target_apic_id;
    return QM_ERR_NOT_FOUND;
}

qm_status_t qm_smp_cpu_local_complete_test_ipi(uint32_t logical_id,
                                               qm_status_t send_status)
{
    (void)logical_id;
    (void)send_status;
    return QM_OK;
}

uint64_t qm_x86_64_cpu_boot_stack_top(uint32_t logical_id)
{
    if (logical_id >= QM_SMP_MAX_CPUS)
        return 0U;
    return 0x4000ULL + (uint64_t)logical_id * 0x4000ULL;
}

static qm_status_t send_ipi(void *opaque, uint8_t apic_id,
                            uint8_t vector, uint8_t delivery_mode)
{
    struct fake_ap *fake = opaque;
    assert(apic_id == 0x31U);
    ++fake->sends;
    if (delivery_mode == QM_LAPIC_IPI_INIT) {
        assert(vector == 0U);
    } else if (delivery_mode == QM_LAPIC_IPI_STARTUP) {
        assert(vector == 0x08U);
    } else {
        return QM_ERR_NOT_SUPPORTED;
    }
    return QM_OK;
}

static qm_status_t deassert_init(void *opaque, uint8_t apic_id)
{
    struct fake_ap *fake = opaque;
    assert(apic_id == 0x31U);
    ++fake->sends;
    return fake->fail_deassert ? QM_ERR_IO : QM_OK;
}

static int is_online(void *opaque, uint8_t apic_id)
{
    struct fake_ap *fake = opaque;
    ++fake->online_checks;
    return apic_id == fake->online_apic &&
           fake->online_checks >= 3U;
}

static void delay_us(void *opaque, uint32_t microseconds)
{
    struct fake_ap *fake = opaque;
    assert(fake->delays < 16U);
    fake->delay_values[fake->delays] = microseconds;
    ++fake->delays;
}

int main(void)
{
    struct fake_ap fake;
    qm_ap_startup_params_t params;
    uint8_t params_page[4096];
    uint8_t trampoline_page[4096];
    uint8_t trampoline_code[64];
    const qm_ap_startup_ops_t ops = { send_ipi, deassert_init,
                                      is_online, delay_us };

    assert(qm_ap_startup_layout_validate() == QM_OK);
    assert(qm_ap_startup_trampoline_vector() == 0x08U);
    assert(qm_ap_startup_params_init(&params, 3U, 0x2AU,
                                     0x1000ULL, 0x4000ULL,
                                     0x3000ULL, 0xFEE00000ULL,
                                     0x200000ULL) == QM_OK);
    assert(qm_ap_startup_params_validate(&params) == QM_OK);
    assert(params.magic == QM_AP_STARTUP_PARAMS_MAGIC);
    assert(params.logical_id == 3U);
    assert(params.apic_id == 0x2AU);
    assert(params.cr3 == 0x1000ULL);
    assert(params.rsp0 == 0x3000ULL);
    assert(params.ap_entry == 0x200000ULL);
    assert(params.bsp_ready == 1U);
    assert(params.boot_stack_top == 0x4000ULL);
    assert(params.lapic_physical_base == 0xFEE00000ULL);
    assert(sizeof(params) == 128U);
    params.boot_stack_top = 0U;
    assert(qm_ap_startup_params_validate(&params) == QM_ERR_INVALID);
    params.boot_stack_top = 0x4000ULL;
    params.lapic_physical_base = 0xFEE00001ULL;
    assert(qm_ap_startup_params_validate(&params) == QM_ERR_INVALID);
    params.lapic_physical_base = 0xFEE00000ULL;
    params.magic = 0U;
    assert(qm_ap_startup_params_validate(&params) == QM_ERR_CORRUPT);
    params.magic = QM_AP_STARTUP_PARAMS_MAGIC;
    memset(trampoline_code, 0xA5, sizeof(trampoline_code));
    assert(qm_ap_startup_install(params_page, trampoline_page,
                                 &params, trampoline_code,
                                 sizeof(trampoline_code)) == QM_OK);
    assert(memcmp(params_page, &params, sizeof(params)) == 0);
    assert(memcmp(trampoline_page, trampoline_code,
                  sizeof(trampoline_code)) == 0);
    assert(trampoline_page[sizeof(trampoline_code)] == 0U);
    assert(qm_ap_startup_install(params_page, trampoline_page,
                                 &params, trampoline_code, 4097U) ==
           QM_ERR_NO_SPACE);

    fake.sends = 0U;
    fake.delays = 0U;
    fake.online_checks = 0U;
    fake.online_apic = 0x31U;
    fake.fail_deassert = 0;

    assert(qm_ap_startup_one(&ops, &fake, 0x31U, 0x08U, 20U) == QM_OK);
    assert(fake.sends == 3U);
    assert(fake.delays == 5U);
    assert(fake.delay_values[0] == 10000U);
    assert(fake.delay_values[1] == 200U);
    assert(fake.delay_values[2] == 200U);
    assert(fake.delay_values[3] == 1000U);
    assert(fake.delay_values[4] == 1000U);
    assert(fake.online_checks >= 3U);

    fake.online_apic = 0x32U;
    fake.online_checks = 0U;
    fake.sends = 0U;
    assert(qm_ap_startup_one(&ops, &fake, 0x31U, 0x08U, 3U) == QM_ERR_TIMEOUT);
    assert(fake.sends == 4U);
    fake.fail_deassert = 1;
    fake.sends = 0U;
    fake.delays = 0U;
    assert(qm_ap_startup_one(&ops, &fake, 0x31U, 0x08U, 3U) == QM_ERR_IO);
    assert(fake.sends == 2U);
    assert(fake.delays == 1U);
    assert(qm_ap_startup_one(NULL, &fake, 0x31U, 0x08U, 3U) ==
           QM_ERR_INVALID);

    puts("AP INIT/SIPI bounded startup handshake tests: PASS");
    return 0;
}
