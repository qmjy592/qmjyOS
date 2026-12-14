#include "arch/x86_64/smp/ap_startup.h"
#include "arch/x86_64/apic/lapic.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

struct fake_ap {
    uint32_t sends;
    uint32_t delays;
    uint32_t online_checks;
    uint8_t online_apic;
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

static int is_online(void *opaque, uint8_t apic_id)
{
    struct fake_ap *fake = opaque;
    ++fake->online_checks;
    return apic_id == fake->online_apic &&
           fake->online_checks >= 3U;
}

static void delay(void *opaque)
{
    struct fake_ap *fake = opaque;
    ++fake->delays;
}

int main(void)
{
    struct fake_ap fake;
    const qm_ap_startup_ops_t ops = { send_ipi, is_online, delay };

    fake.sends = 0U;
    fake.delays = 0U;
    fake.online_checks = 0U;
    fake.online_apic = 0x31U;

    assert(qm_ap_startup_one(&ops, &fake, 0x31U, 0x08U, 20U) == QM_OK);
    assert(fake.sends == 2U);
    assert(fake.delays >= 1U);
    assert(fake.online_checks >= 3U);

    fake.online_apic = 0x32U;
    fake.online_checks = 0U;
    fake.sends = 0U;
    assert(qm_ap_startup_one(&ops, &fake, 0x31U, 0x08U, 3U) == QM_ERR_TIMEOUT);
    assert(fake.sends == 3U);
    assert(qm_ap_startup_one(NULL, &fake, 0x31U, 0x08U, 3U) ==
           QM_ERR_INVALID);

    puts("AP INIT/SIPI bounded startup handshake tests: PASS");
    return 0;
}
