#include "arch/x86_64/smp/ap_startup.h"
#include "arch/x86_64/apic/lapic.h"

#include <assert.h>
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
    const qm_ap_startup_ops_t ops = { send_ipi, deassert_init,
                                      is_online, delay_us };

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
