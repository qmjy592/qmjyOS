#include "qmjy/block.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#define TEST_DEVICE_ID 0xB10C0001ULL
#define TEST_SECTORS 32U
#define TEST_SECTOR_SIZE 512U

static uint8_t storage[TEST_SECTORS][TEST_SECTOR_SIZE];
static uint32_t read_calls;
static uint32_t write_calls;
static uint32_t flush_calls;
static qm_status_t unregister_during_read_status;

static qm_status_t fake_read(qm_block_device_id_t id, qm_u64_t lba,
                             qm_u32_t count, void *buffer)
{
    (void)id;
    ++read_calls;
    if (unregister_during_read_status == QM_ERR_UNKNOWN) {
        unregister_during_read_status = qm_block_device_unregister(id);
    }
    for (qm_u32_t i = 0; i < count; ++i) {
        uint8_t *out = (uint8_t *)buffer + (size_t)i * TEST_SECTOR_SIZE;
        for (qm_u32_t j = 0; j < TEST_SECTOR_SIZE; ++j)
            out[j] = storage[lba + i][j];
    }
    return QM_OK;
}

static qm_status_t fake_write(qm_block_device_id_t id, qm_u64_t lba,
                              qm_u32_t count, const void *buffer)
{
    (void)id;
    ++write_calls;
    for (qm_u32_t i = 0; i < count; ++i) {
        const uint8_t *in = (const uint8_t *)buffer +
                            (size_t)i * TEST_SECTOR_SIZE;
        for (qm_u32_t j = 0; j < TEST_SECTOR_SIZE; ++j)
            storage[lba + i][j] = in[j];
    }
    return QM_OK;
}

static qm_status_t fake_flush(qm_block_device_id_t id)
{
    (void)id;
    ++flush_calls;
    return QM_OK;
}

int main(void)
{
    const qm_block_device_info_t info = {
        TEST_DEVICE_ID, TEST_SECTORS, TEST_SECTOR_SIZE, 0U, "fake-disk"
    };
    const qm_block_device_ops_t ops = { fake_read, fake_write, fake_flush };
    const qm_block_device_info_t read_only_info = {
        TEST_DEVICE_ID + 1U, TEST_SECTORS, TEST_SECTOR_SIZE,
        QM_BLOCK_FLAG_READ_ONLY, "read-only-disk"
    };
    const qm_block_device_ops_t read_only_ops = { fake_read, NULL, NULL };
    qm_block_device_info_t queried;
    uint8_t write_buffer[TEST_SECTOR_SIZE * 2U];
    uint8_t read_buffer[TEST_SECTOR_SIZE * 2U];

    for (uint32_t i = 0; i < sizeof(write_buffer); ++i)
        write_buffer[i] = (uint8_t)(i * 17U + 3U);

    assert(qm_block_device_register(NULL, &ops) == QM_ERR_INVALID);
    assert(qm_block_device_register(&info, NULL) == QM_ERR_INVALID);
    assert(qm_block_device_register(&info, &ops) == QM_OK);
    assert(qm_block_device_register(&info, &ops) == QM_ERR_EXISTS);
    assert(qm_block_get_info(TEST_DEVICE_ID, &queried) == QM_OK);
    assert(queried.block_count == TEST_SECTORS);
    assert(queried.block_size == TEST_SECTOR_SIZE);

    assert(qm_block_write(TEST_DEVICE_ID, 3U, 2U, write_buffer) == QM_OK);
    unregister_during_read_status = QM_ERR_UNKNOWN;
    assert(qm_block_read(TEST_DEVICE_ID, 3U, 2U, read_buffer) == QM_OK);
    assert(unregister_during_read_status == QM_ERR_BUSY);
    for (uint32_t i = 0; i < sizeof(read_buffer); ++i)
        assert(read_buffer[i] == write_buffer[i]);
    assert(qm_block_flush(TEST_DEVICE_ID) == QM_OK);
    assert(read_calls == 1U && write_calls == 1U && flush_calls == 1U);

    assert(qm_block_read(TEST_DEVICE_ID, TEST_SECTORS, 1U,
                         read_buffer) == QM_ERR_RANGE);
    assert(qm_block_read(TEST_DEVICE_ID, TEST_SECTORS - 1U, 2U,
                         read_buffer) == QM_ERR_RANGE);
    assert(qm_block_write(TEST_DEVICE_ID, TEST_SECTORS - 1U, 2U,
                          write_buffer) == QM_ERR_RANGE);
    assert(qm_block_read(TEST_DEVICE_ID, 0U, 1U, NULL) == QM_ERR_RANGE);
    assert(qm_block_read(TEST_DEVICE_ID, 0U, 0U, NULL) == QM_OK);
    assert(qm_block_write(TEST_DEVICE_ID, 0U, 0U, NULL) == QM_OK);

    assert(qm_block_device_register(&read_only_info, &read_only_ops) == QM_OK);
    assert(qm_block_write(TEST_DEVICE_ID + 1U, 0U, 1U,
                          write_buffer) == QM_ERR_PERMISSION);
    assert(qm_block_flush(TEST_DEVICE_ID + 1U) == QM_ERR_NOT_SUPPORTED);

    assert(qm_block_device_unregister(TEST_DEVICE_ID) == QM_OK);
    assert(qm_block_device_unregister(TEST_DEVICE_ID) == QM_ERR_NOT_FOUND);
    assert(qm_block_read(TEST_DEVICE_ID, 0U, 1U,
                         read_buffer) == QM_ERR_NOT_FOUND);
    assert(qm_block_device_unregister(TEST_DEVICE_ID + 1U) == QM_OK);

    puts("Block device registration, permissions, bounds, I/O and flush: PASS");
    return 0;
}
