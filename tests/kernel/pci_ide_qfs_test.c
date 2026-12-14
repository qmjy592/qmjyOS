#include "qmjy/block.h"
#include "qmjy/pci.h"
#include "drivers/storage/pci_ide.h"
#include "fs/partition/mbr.h"
#include "fs/qfs/qfs.h"
#include "fs/vfs/vfs.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TEST_DEVICE_ID 0x5043495146530001ULL
#define TEST_DISK_SECTORS 4096U
#define TEST_SECTOR_SIZE 512U
#define TEST_PARTITION_START 1U
#define TEST_PARTITION_SECTORS 2048U

struct fake_pci_function {
    uint8_t device;
    uint32_t id;
    uint32_t command_status;
    uint32_t class_register;
    uint32_t header_register;
};

struct fake_pci_config {
    struct fake_pci_function *functions;
    size_t function_count;
};

static uint8_t test_disk[TEST_DISK_SECTORS][TEST_SECTOR_SIZE];
static uint32_t attach_calls;
static qm_pci_address_t attached_address;
static struct vfs_node vfs_root_node;
static struct vfs_node disk_mountpoint;

static struct fake_pci_function *fake_find_function(
    struct fake_pci_config *config,
    qm_pci_address_t address)
{
    size_t i;

    for (i = 0U; i < config->function_count; ++i) {
        struct fake_pci_function *function = &config->functions[i];
        if (address.bus == 0U && address.function == 0U &&
            address.device == function->device)
            return function;
    }
    return NULL;
}

static qm_status_t fake_pci_read32(void *context,
                                   qm_pci_address_t address,
                                   uint16_t offset,
                                   uint32_t *value)
{
    struct fake_pci_config *config = (struct fake_pci_config *)context;
    struct fake_pci_function *function;

    if (config == NULL || value == NULL || address.device >= 32U ||
        address.function >= 8U || (offset & 3U) != 0U || offset >= 256U)
        return QM_ERR_INVALID;
    function = fake_find_function(config, address);
    if (function == NULL) {
        *value = 0xFFFFFFFFU;
        return QM_OK;
    }

    switch (offset) {
    case 0x00U: *value = function->id; return QM_OK;
    case 0x04U: *value = function->command_status; return QM_OK;
    case 0x08U: *value = function->class_register; return QM_OK;
    case 0x0CU: *value = function->header_register; return QM_OK;
    default: *value = 0U; return QM_OK;
    }
}

static qm_status_t fake_pci_write32(void *context,
                                    qm_pci_address_t address,
                                    uint16_t offset,
                                    uint32_t value)
{
    struct fake_pci_config *config = (struct fake_pci_config *)context;
    struct fake_pci_function *function;

    if (config == NULL || (offset & 3U) != 0U)
        return QM_ERR_INVALID;
    function = fake_find_function(config, address);
    if (function == NULL)
        return QM_ERR_NOT_FOUND;
    if (offset != 0x04U)
        return QM_ERR_NOT_SUPPORTED;

    function->command_status = (function->command_status & 0xFFFF0000U) |
                               (value & 0xFFFFU);
    return QM_OK;
}

static qm_status_t disk_read(qm_block_device_id_t id, qm_u64_t lba,
                             qm_u32_t count, void *buffer)
{
    if (id != TEST_DEVICE_ID || buffer == NULL || count == 0U ||
        lba >= TEST_DISK_SECTORS || count > TEST_DISK_SECTORS - lba)
        return QM_ERR_RANGE;
    memcpy(buffer, &test_disk[lba][0], (size_t)count * TEST_SECTOR_SIZE);
    return QM_OK;
}

static qm_status_t disk_write(qm_block_device_id_t id, qm_u64_t lba,
                              qm_u32_t count, const void *buffer)
{
    if (id != TEST_DEVICE_ID || buffer == NULL || count == 0U ||
        lba >= TEST_DISK_SECTORS || count > TEST_DISK_SECTORS - lba)
        return QM_ERR_RANGE;
    memcpy(&test_disk[lba][0], buffer, (size_t)count * TEST_SECTOR_SIZE);
    return QM_OK;
}

static qm_status_t disk_flush(qm_block_device_id_t id)
{
    return id == TEST_DEVICE_ID ? QM_OK : QM_ERR_NOT_FOUND;
}

static const qm_block_device_ops_t disk_ops = {
    .read = disk_read,
    .write = disk_write,
    .flush = disk_flush
};

static void write_le32(uint8_t *destination, uint32_t value)
{
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

static qm_status_t attach_fake_disk(void *context,
                                    const qm_pci_device_t *device)
{
    qm_block_device_info_t info = {
        TEST_DEVICE_ID, TEST_DISK_SECTORS, TEST_SECTOR_SIZE, 0U, "pci-test-disk"
    };
    qm_partition_t partition = {
        TEST_DEVICE_ID, 0U, 0x83U, 0U,
        TEST_PARTITION_START, TEST_PARTITION_SECTORS
    };
    uint8_t *partition_entry;
    qm_status_t status;

    (void)context;
    assert(device != NULL);
    assert(device->class_code == QM_PCI_CLASS_MASS_STORAGE);
    assert(device->subclass == QM_PCI_SUBCLASS_IDE);
    ++attach_calls;
    attached_address = device->address;

    status = qm_block_device_register(&info, &disk_ops);
    if (status != QM_OK)
        return status;
    if (qfs_format(&partition) != VFS_OK)
        return QM_ERR_IO;

    partition_entry = &test_disk[0][446];
    partition_entry[0] = 0U;
    partition_entry[4] = partition.type;
    write_le32(&partition_entry[8], (uint32_t)partition.start_lba);
    write_le32(&partition_entry[12], (uint32_t)partition.sector_count);
    test_disk[0][510] = 0x55U;
    test_disk[0][511] = 0xAAU;
    return QM_OK;
}

int main(void)
{
    struct fake_pci_function functions[] = {
        { 1U, 0x10011234U, 0x00000001U, 0x01010200U, 0U },
        { 2U, 0x10021234U, 0x00000000U, 0x01010000U, 0U },
        { 3U, 0x10031234U, 0x00000001U, 0x01010000U, 0U }
    };
    struct fake_pci_config config = { functions, 3U };
    const qm_pci_config_ops_t pci_ops = {
        fake_pci_read32, fake_pci_write32
    };
    qm_partition_t partitions[QM_MBR_PARTITION_COUNT];
    qm_u32_t partition_count = 0U;
    uint32_t pci_device_count = 0U;
    uint32_t legacy_ide_count = 0U;
    struct vfs_node *file = NULL;
    struct vfs_node *found = NULL;
    const char contents[] = "PCI-to-block-to-QFS integration";
    char readback[sizeof(contents)];

    memset(test_disk, 0, sizeof(test_disk));
    pci_device_count = 1U;
    legacy_ide_count = 1U;
    assert(qm_pci_ide_discover_with_ops(
               NULL, &config, attach_fake_disk, NULL,
               &pci_device_count, &legacy_ide_count) == QM_ERR_INVALID);
    assert(pci_device_count == 0U && legacy_ide_count == 0U);
    assert(qm_pci_ide_discover_with_ops(
               &pci_ops, &config, attach_fake_disk, NULL,
               &pci_device_count, &legacy_ide_count) == QM_OK);
    assert(pci_device_count == 3U);
    assert(legacy_ide_count == 1U);
    assert(attach_calls == 1U);
    assert(attached_address.bus == 0U && attached_address.device == 3U);

    assert(qm_mbr_scan(TEST_DEVICE_ID, partitions,
                       QM_MBR_PARTITION_COUNT, &partition_count) == 0);
    assert(partition_count == 1U);
    assert(partitions[0].start_lba == TEST_PARTITION_START);
    assert(partitions[0].sector_count == TEST_PARTITION_SECTORS);

    memset(&vfs_root_node, 0, sizeof(vfs_root_node));
    vfs_root_node.name = "/";
    vfs_root_node.type = VFS_NODE_DIRECTORY;
    assert(vfs_init(&vfs_root_node) == VFS_OK);
    assert(vfs_register_filesystem(qfs_filesystem()) == VFS_OK);
    memset(&disk_mountpoint, 0, sizeof(disk_mountpoint));
    disk_mountpoint.name = "disk";
    disk_mountpoint.type = VFS_NODE_DIRECTORY;
    assert(vfs_add_child(&vfs_root_node, &disk_mountpoint) == VFS_OK);
    assert(qfs_mount_at(&partitions[0], "/disk") == VFS_OK);
    assert(vfs_create(qfs_root(), "pci.txt", VFS_NODE_FILE, &file) == VFS_OK);
    assert(file != NULL);
    assert(vfs_write(file, 0U, contents, sizeof(contents)) ==
           (int)sizeof(contents));
    assert(qfs_unmount() == VFS_OK);
    assert(qfs_mount_at(&partitions[0], "/disk") == VFS_OK);
    assert(vfs_lookup("/disk/pci.txt", &found) == VFS_OK);
    assert(found != NULL);
    memset(readback, 0, sizeof(readback));
    assert(vfs_read(found, 0U, readback, sizeof(readback)) ==
           (int)sizeof(readback));
    assert(memcmp(readback, contents, sizeof(contents)) == 0);

    puts("PCI IDE binding, block registration, MBR scan and QFS mount: PASS");
    return 0;
}
