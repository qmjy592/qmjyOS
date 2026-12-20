#ifndef QMJY_QBOOT_CONFIG_H
#define QMJY_QBOOT_CONFIG_H

#include <stdint.h>
#include "qmjy/error.h"

/* One-sector little-endian record shared by BIOS LBA 17 and the UEFI ESP. */
#define QM_QBOOT_CONFIG_SIZE 512U
#define QM_QBOOT_CONFIG_VERSION 1U
#define QM_QBOOT_ENTRY_NORMAL 0U
#define QM_QBOOT_ENTRY_RECOVERY 1U
#define QM_QBOOT_ENTRY_COUNT 2U

/* Fields: magic[0:8], version[8:10], size[10:12], default[12],
 * entry_count[13], reserved[14:16], CRC-32[16:20], zeroed tail[20:512]. */
qm_status_t qm_qboot_config_parse(const void *bytes, uint32_t length,
                                  uint8_t *default_entry);
qm_status_t qm_qboot_config_create(uint8_t default_entry,
                                   uint8_t out[QM_QBOOT_CONFIG_SIZE]);

#endif
