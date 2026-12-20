#include "boot/common/qboot_config.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void)
{
    uint8_t config[QM_QBOOT_CONFIG_SIZE];
    uint8_t entry = 0xFFU;

    assert(qm_qboot_config_create(QM_QBOOT_ENTRY_NORMAL, config) == QM_OK);
    assert(qm_qboot_config_parse(config, sizeof(config), &entry) == QM_OK);
    assert(entry == QM_QBOOT_ENTRY_NORMAL);

    assert(qm_qboot_config_create(QM_QBOOT_ENTRY_RECOVERY, config) == QM_OK);
    assert(qm_qboot_config_parse(config, sizeof(config), &entry) == QM_OK);
    assert(entry == QM_QBOOT_ENTRY_RECOVERY);

    assert(qm_qboot_config_parse(config, sizeof(config) - 1U, &entry) ==
           QM_ERR_RANGE);
    assert(qm_qboot_config_parse(config, sizeof(config), NULL) ==
           QM_ERR_INVALID);
    assert(qm_qboot_config_create(QM_QBOOT_ENTRY_COUNT, config) ==
           QM_ERR_INVALID);

    config[12] = QM_QBOOT_ENTRY_COUNT;
    assert(qm_qboot_config_parse(config, sizeof(config), &entry) ==
           QM_ERR_CORRUPT);
    assert(qm_qboot_config_create(QM_QBOOT_ENTRY_NORMAL, config) == QM_OK);
    config[100] = 1U;
    assert(qm_qboot_config_parse(config, sizeof(config), &entry) ==
           QM_ERR_CORRUPT);
    assert(qm_qboot_config_create(QM_QBOOT_ENTRY_NORMAL, config) == QM_OK);
    config[16] ^= 0x01U;
    assert(qm_qboot_config_parse(config, sizeof(config), &entry) ==
           QM_ERR_CORRUPT);
    assert(qm_qboot_config_create(QM_QBOOT_ENTRY_NORMAL, config) == QM_OK);
    config[20] ^= 0x80U;
    assert(qm_qboot_config_parse(config, sizeof(config), &entry) ==
           QM_ERR_CORRUPT);
    assert(qm_qboot_config_create(QM_QBOOT_ENTRY_NORMAL, config) == QM_OK);
    config[0] ^= 1U;
    assert(qm_qboot_config_parse(config, sizeof(config), &entry) ==
           QM_ERR_CORRUPT);

    puts("QBoot persistent config format tests: PASS");
    return 0;
}
