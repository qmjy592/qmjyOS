#include "qboot_config.h"

#include <stddef.h>

static const uint8_t qboot_config_magic[8] = {
    'Q', 'B', 'O', 'O', 'T', 'C', 'F', 'G'
};

static uint16_t read_le16(const uint8_t *bytes)
{
    return (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
}

static uint32_t read_le32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static void write_le16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

static void write_le32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static uint32_t config_crc32(const uint8_t *bytes)
{
    uint32_t crc = 0xFFFFFFFFU;
    uint32_t i;

    for (i = 0; i < QM_QBOOT_CONFIG_SIZE; ++i) {
        uint8_t value = (i >= 16U && i < 20U) ? 0U : bytes[i];
        unsigned int bit;
        crc ^= value;
        for (bit = 0; bit < 8U; ++bit)
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320U : 0U);
    }
    return ~crc;
}

qm_status_t qm_qboot_config_parse(const void *opaque, uint32_t length,
                                  uint8_t *default_entry)
{
    const uint8_t *bytes = (const uint8_t *)opaque;
    uint32_t i;

    if (bytes == NULL || default_entry == NULL)
        return QM_ERR_INVALID;
    if (length != QM_QBOOT_CONFIG_SIZE)
        return QM_ERR_RANGE;
    for (i = 0; i < sizeof(qboot_config_magic); ++i) {
        if (bytes[i] != qboot_config_magic[i])
            return QM_ERR_CORRUPT;
    }
    if (read_le16(bytes + 8U) != QM_QBOOT_CONFIG_VERSION ||
        read_le16(bytes + 10U) != QM_QBOOT_CONFIG_SIZE ||
        bytes[13] != QM_QBOOT_ENTRY_COUNT ||
        bytes[12] >= QM_QBOOT_ENTRY_COUNT ||
        bytes[14] != 0U || bytes[15] != 0U ||
        read_le32(bytes + 16U) != config_crc32(bytes))
        return QM_ERR_CORRUPT;
    for (i = 20U; i < QM_QBOOT_CONFIG_SIZE; ++i) {
        if (bytes[i] != 0U)
            return QM_ERR_CORRUPT;
    }
    *default_entry = bytes[12];
    return QM_OK;
}

qm_status_t qm_qboot_config_create(uint8_t default_entry,
                                   uint8_t out[QM_QBOOT_CONFIG_SIZE])
{
    uint32_t i;

    if (out == NULL || default_entry >= QM_QBOOT_ENTRY_COUNT)
        return QM_ERR_INVALID;
    for (i = 0; i < QM_QBOOT_CONFIG_SIZE; ++i)
        out[i] = 0U;
    for (i = 0; i < sizeof(qboot_config_magic); ++i)
        out[i] = qboot_config_magic[i];
    write_le16(out + 8U, QM_QBOOT_CONFIG_VERSION);
    write_le16(out + 10U, QM_QBOOT_CONFIG_SIZE);
    out[12] = default_entry;
    out[13] = QM_QBOOT_ENTRY_COUNT;
    write_le32(out + 16U, config_crc32(out));
    return QM_OK;
}
