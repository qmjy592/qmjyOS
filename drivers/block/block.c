#include "../../include/qmjy/block.h"
#include "qmjy/spinlock.h"

#define QM_BLOCK_MAX_DEVICES 8U

struct qm_block_device_entry {
    qm_block_device_info_t info;
    qm_block_device_ops_t ops;
    qm_u32_t active_ops;
    qm_u8_t used;
    qm_u8_t removing;
};

static struct qm_block_device_entry devices[QM_BLOCK_MAX_DEVICES];
static qm_spinlock_t g_block_lock = QM_SPINLOCK_INITIALIZER;

static int block_find_locked(qm_block_device_id_t id)
{
    qm_u32_t i;

    for (i = 0U; i < QM_BLOCK_MAX_DEVICES; ++i) {
        if (devices[i].used && devices[i].info.id == id)
            return (int)i;
    }
    return -1;
}

static qm_status_t block_acquire(qm_block_device_id_t id,
                                 qm_block_device_info_t *info,
                                 qm_block_device_ops_t *ops,
                                 int *out_index)
{
    int index;
    uintptr_t flags;

    if (info == 0 || ops == 0 || out_index == 0)
        return QM_ERR_INVALID;

    flags = qm_spin_lock_irqsave(&g_block_lock);
    index = block_find_locked(id);
    if (index < 0) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    if (devices[index].removing) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_BUSY;
    }
    if (devices[index].active_ops == UINT32_MAX) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_OVERFLOW;
    }

    ++devices[index].active_ops;
    *info = devices[index].info;
    *ops = devices[index].ops;
    *out_index = index;
    qm_spin_unlock_irqrestore(&g_block_lock, flags);
    return QM_OK;
}

static void block_release(int index)
{
    uintptr_t flags;
    if (index < 0 || index >= (int)QM_BLOCK_MAX_DEVICES)
        return;
    flags = qm_spin_lock_irqsave(&g_block_lock);
    if (devices[index].used && devices[index].active_ops != 0U)
        --devices[index].active_ops;
    qm_spin_unlock_irqrestore(&g_block_lock, flags);
}

qm_status_t qm_block_device_register(
    const qm_block_device_info_t *info,
    const qm_block_device_ops_t *ops)
{
    qm_u32_t i;
    int free_index = -1;
    uintptr_t flags;

    if (info == 0 || ops == 0)
        return QM_ERR_INVALID;
    if (info->id == 0U || info->block_count == 0U ||
        info->block_size == 0U || ops->read == 0)
        return QM_ERR_INVALID;
    if ((info->flags & ~(QM_BLOCK_FLAG_READ_ONLY |
                         QM_BLOCK_FLAG_REMOVABLE |
                         QM_BLOCK_FLAG_BOOT_DEVICE)) != 0U)
        return QM_ERR_INVALID;
    if ((info->flags & QM_BLOCK_FLAG_READ_ONLY) == 0U && ops->write == 0)
        return QM_ERR_INVALID;

    flags = qm_spin_lock_irqsave(&g_block_lock);
    if (block_find_locked(info->id) >= 0) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_EXISTS;
    }
    for (i = 0U; i < QM_BLOCK_MAX_DEVICES; ++i) {
        if (!devices[i].used) {
            free_index = (int)i;
            break;
        }
    }
    if (free_index < 0) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_NO_SPACE;
    }

    devices[free_index].info = *info;
    devices[free_index].ops = *ops;
    devices[free_index].active_ops = 0U;
    devices[free_index].removing = 0U;
    devices[free_index].used = 1U;
    qm_spin_unlock_irqrestore(&g_block_lock, flags);
    return QM_OK;
}

qm_status_t qm_block_device_unregister(qm_block_device_id_t id)
{
    int index;
    uintptr_t flags = qm_spin_lock_irqsave(&g_block_lock);

    index = block_find_locked(id);
    if (index < 0) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    if (devices[index].active_ops != 0U || devices[index].removing) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_BUSY;
    }

    devices[index].removing = 1U;
    devices[index].used = 0U;
    devices[index].info.id = 0U;
    devices[index].info.block_count = 0U;
    devices[index].info.block_size = 0U;
    devices[index].info.flags = 0U;
    devices[index].info.name = 0;
    devices[index].ops.read = 0;
    devices[index].ops.write = 0;
    devices[index].ops.flush = 0;
    devices[index].removing = 0U;
    qm_spin_unlock_irqrestore(&g_block_lock, flags);
    return QM_OK;
}

qm_status_t qm_block_read(qm_block_device_id_t id,
                          qm_u64_t lba,
                          qm_u32_t count,
                          void *buffer)
{
    qm_block_device_info_t info;
    qm_block_device_ops_t ops;
    qm_status_t status;
    int index;

    status = block_acquire(id, &info, &ops, &index);
    if (status != QM_OK)
        return status;
    if (count == 0U) {
        block_release(index);
        return QM_OK;
    }
    if (buffer == 0 || lba >= info.block_count ||
        (qm_u64_t)count > info.block_count - lba) {
        block_release(index);
        return QM_ERR_RANGE;
    }

    status = ops.read(id, lba, count, buffer);
    block_release(index);
    return status;
}

qm_status_t qm_block_write(qm_block_device_id_t id,
                           qm_u64_t lba,
                           qm_u32_t count,
                           const void *buffer)
{
    qm_block_device_info_t info;
    qm_block_device_ops_t ops;
    qm_status_t status;
    int index;

    status = block_acquire(id, &info, &ops, &index);
    if (status != QM_OK)
        return status;
    if (count == 0U) {
        block_release(index);
        return QM_OK;
    }
    if (buffer == 0 || lba >= info.block_count ||
        (qm_u64_t)count > info.block_count - lba) {
        block_release(index);
        return QM_ERR_RANGE;
    }
    if ((info.flags & QM_BLOCK_FLAG_READ_ONLY) != 0U) {
        block_release(index);
        return QM_ERR_PERMISSION;
    }
    if (ops.write == 0) {
        block_release(index);
        return QM_ERR_NOT_SUPPORTED;
    }

    status = ops.write(id, lba, count, buffer);
    block_release(index);
    return status;
}

qm_status_t qm_block_flush(qm_block_device_id_t id)
{
    qm_block_device_info_t info;
    qm_block_device_ops_t ops;
    qm_status_t status;
    int index;
    (void)info;

    status = block_acquire(id, &info, &ops, &index);
    if (status != QM_OK)
        return status;
    if (ops.flush == 0) {
        block_release(index);
        return QM_ERR_NOT_SUPPORTED;
    }

    status = ops.flush(id);
    block_release(index);
    return status;
}

qm_status_t qm_block_get_info(qm_block_device_id_t id,
                              qm_block_device_info_t *out_info)
{
    int index;
    uintptr_t flags;

    if (out_info == 0)
        return QM_ERR_INVALID;
    flags = qm_spin_lock_irqsave(&g_block_lock);
    index = block_find_locked(id);
    if (index < 0) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    if (devices[index].removing) {
        qm_spin_unlock_irqrestore(&g_block_lock, flags);
        return QM_ERR_BUSY;
    }
    *out_info = devices[index].info;
    qm_spin_unlock_irqrestore(&g_block_lock, flags);
    return QM_OK;
}
