#include "arch/x86_64/apic/ioapic.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct fake_ioapic {
    uint32_t regs[256];
    uint32_t writes;
    int fail_write_reg;
};

static qm_status_t fake_read(void *opaque, uint8_t reg, uint32_t *value)
{
    struct fake_ioapic *hw = opaque;
    if (value == NULL)
        return QM_ERR_INVALID;
    *value = hw->regs[reg];
    return QM_OK;
}

static qm_status_t fake_write(void *opaque, uint8_t reg, uint32_t value)
{
    struct fake_ioapic *hw = opaque;
    if ((int)reg == hw->fail_write_reg)
        return QM_ERR_IO;
    hw->regs[reg] = value;
    ++hw->writes;
    return QM_OK;
}

int main(void)
{
    struct fake_ioapic hw;
    qm_ioapic_t ioapic;
    const qm_ioapic_ops_t ops = { fake_read, fake_write };
    uint32_t low;

    memset(&hw, 0, sizeof(hw));
    memset(&ioapic, 0, sizeof(ioapic));
    hw.fail_write_reg = -1;
    hw.regs[QM_IOAPIC_REG_ID] = 0x03000000U;
    hw.regs[QM_IOAPIC_REG_VERSION] = 0x00170011U; /* 24 entries */

    assert(qm_ioapic_init(&ioapic, &ops, &hw, 24U) == QM_OK);
    assert(ioapic.id == 3U && ioapic.version == 0x11U);
    assert(ioapic.redirection_count == 24U);
    assert(qm_ioapic_route_gsi(&ioapic, 24U, 0x40U, 2U,
           QM_IOAPIC_ROUTE_ACTIVE_LOW | QM_IOAPIC_ROUTE_LEVEL) == QM_OK);
    assert(hw.regs[QM_IOAPIC_REG_REDIR_BASE] ==
           (0x40U | QM_IOAPIC_REDIR_ACTIVE_LOW | QM_IOAPIC_REDIR_LEVEL));
    assert(hw.regs[QM_IOAPIC_REG_REDIR_BASE + 1U] == 0x02000000U);

    assert(qm_ioapic_route_gsi(&ioapic, 47U, 0x41U, 7U,
           QM_IOAPIC_ROUTE_MASKED) == QM_OK);
    low = hw.regs[QM_IOAPIC_REG_REDIR_BASE + 46U];
    assert((low & QM_IOAPIC_REDIR_MASK) != 0U);
    assert(qm_ioapic_mask_gsi(&ioapic, 47U, 0) == QM_OK);
    assert((hw.regs[QM_IOAPIC_REG_REDIR_BASE + 46U] &
            QM_IOAPIC_REDIR_MASK) == 0U);
    assert(qm_ioapic_mask_gsi(&ioapic, 47U, 1) == QM_OK);
    assert(qm_ioapic_mask_gsi(&ioapic, 47U, 2) == QM_ERR_INVALID);
    assert(qm_ioapic_route_gsi(&ioapic, 48U, 0x42U, 1U, 0U) ==
           QM_ERR_RANGE);
    assert(qm_ioapic_route_gsi(&ioapic, 24U, 0x1FU, 1U, 0U) ==
           QM_ERR_RANGE);
    assert(qm_ioapic_route_gsi(&ioapic, 24U, 0x40U, 1U, 0x80U) ==
           QM_ERR_RANGE);

    hw.fail_write_reg = QM_IOAPIC_REG_REDIR_BASE;
    assert(qm_ioapic_route_gsi(&ioapic, 24U, 0x43U, 1U, 0U) == QM_ERR_IO);

    puts("IOAPIC GSI bounds, polarity, trigger, destination, mask and error tests: PASS");
    return 0;
}
