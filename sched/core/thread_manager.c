#include "qmjy/task.h"
#include "qmjy/spinlock.h"
#include "thread_manager.h"
#include "task.h"

#include <stddef.h>
#include <stdint.h>

#define QM_KERNEL_PROCESS_MAX 16U
#define QM_KERNEL_THREAD_MAX 32U
#define QM_KERNEL_PROCESS_NAME_MAX 32U
#define QM_KERNEL_PROCESS_ID_BASE 0x4B00000000000000ULL
#define QM_KERNEL_THREAD_ID_BASE  0x5400000000000000ULL

struct kernel_process_record {
    qm_bool_t used;
    qm_process_id_t id;
    qm_u32_t thread_count;
    char name[QM_KERNEL_PROCESS_NAME_MAX];
};

struct kernel_thread_record {
    qm_bool_t used;
    qm_thread_id_t id;
    qm_process_id_t process_id;
    qm_u32_t scheduler_task_id;
    qm_u32_t joiner_task_id;
    qm_u32_t priority;
    qm_task_state_t state;
    int exit_code;
};

static struct kernel_process_record g_processes[QM_KERNEL_PROCESS_MAX];
static struct kernel_thread_record g_threads[QM_KERNEL_THREAD_MAX];
static qm_spinlock_t g_thread_lock = QM_SPINLOCK_INITIALIZER;
static qm_u64_t g_next_process_id = 1;
static qm_u64_t g_next_thread_id = 1;

static qm_size_t string_length(const char *text)
{
    qm_size_t length = 0;
    if (text == NULL)
        return 0;
    while (text[length] != '\0')
        ++length;
    return length;
}

static void string_copy(char *destination, const char *source, qm_size_t size)
{
    qm_size_t i = 0;
    if (size == 0)
        return;
    while (i + 1U < size && source[i] != '\0') {
        destination[i] = source[i];
        ++i;
    }
    destination[i] = '\0';
}

static struct kernel_process_record *find_process(qm_process_id_t id)
{
    qm_u32_t i;
    for (i = 0; i < QM_KERNEL_PROCESS_MAX; ++i) {
        if (g_processes[i].used && g_processes[i].id == id)
            return &g_processes[i];
    }
    return NULL;
}

static struct kernel_thread_record *find_thread(qm_thread_id_t id)
{
    qm_u32_t i;
    for (i = 0; i < QM_KERNEL_THREAD_MAX; ++i) {
        if (g_threads[i].used && g_threads[i].id == id)
            return &g_threads[i];
    }
    return NULL;
}

static struct kernel_thread_record *find_thread_by_task(qm_u32_t task_id)
{
    qm_u32_t i;
    for (i = 0; i < QM_KERNEL_THREAD_MAX; ++i) {
        if (g_threads[i].used &&
            g_threads[i].scheduler_task_id == task_id)
            return &g_threads[i];
    }
    return NULL;
}

qm_status_t qm_process_create(const char *name, qm_process_id_t *out_id)
{
    qm_u32_t i;
    qm_size_t length;
    struct kernel_process_record *free_record = NULL;
    uintptr_t flags;

    if (name == NULL || out_id == NULL)
        return QM_ERR_INVALID;
    length = string_length(name);
    if (length == 0 || length >= QM_KERNEL_PROCESS_NAME_MAX)
        return QM_ERR_INVALID;

    flags = qm_spin_lock_irqsave(&g_thread_lock);
    for (i = 0; i < QM_KERNEL_PROCESS_MAX; ++i) {
        if (!g_processes[i].used) {
            if (free_record == NULL)
                free_record = &g_processes[i];
            continue;
        }
        if (string_length(g_processes[i].name) == length) {
            qm_size_t j;
            for (j = 0; j < length; ++j) {
                if (g_processes[i].name[j] != name[j])
                    break;
            }
            if (j == length) {
                qm_spin_unlock_irqrestore(&g_thread_lock, flags);
                return QM_ERR_EXISTS;
            }
        }
    }
    if (free_record == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NO_SPACE;
    }
    if (g_next_process_id == 0 || g_next_process_id > 0x00FFFFFFFFFFFFFFULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_OVERFLOW;
    }
    free_record->used = QM_TRUE;
    free_record->id = QM_KERNEL_PROCESS_ID_BASE | g_next_process_id++;
    free_record->thread_count = 0;
    string_copy(free_record->name, name, sizeof(free_record->name));
    *out_id = free_record->id;
    qm_spin_unlock_irqrestore(&g_thread_lock, flags);
    return QM_OK;
}

qm_status_t qm_process_destroy(qm_process_id_t id)
{
    struct kernel_process_record *record;
    uintptr_t flags = qm_spin_lock_irqsave(&g_thread_lock);
    record = find_process(id);
    if (record == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    if (record->thread_count != 0) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_BUSY;
    }
    record->used = QM_FALSE;
    record->id = 0;
    record->name[0] = '\0';
    qm_spin_unlock_irqrestore(&g_thread_lock, flags);
    return QM_OK;
}

qm_status_t qm_thread_create(qm_process_id_t process,
                             qm_thread_entry_t entry,
                             void *argument,
                             qm_u32_t priority,
                             qm_thread_id_t *out_id)
{
    struct kernel_process_record *owner;
    struct kernel_thread_record *thread = NULL;
    qm_u32_t i;
    qm_u32_t task_id = TASK_INVALID_ID;
    uintptr_t flags;
    int create_status;

    if (entry == NULL || out_id == NULL || priority > 255U)
        return QM_ERR_INVALID;
    if (!task_scheduler_is_started())
        return QM_ERR_STATE;
    flags = qm_spin_lock_irqsave(&g_thread_lock);
    owner = find_process(process);
    if (owner == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    for (i = 0; i < QM_KERNEL_THREAD_MAX; ++i) {
        if (!g_threads[i].used) {
            thread = &g_threads[i];
            break;
        }
    }
    if (thread == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NO_SPACE;
    }
    if (g_next_thread_id == 0 || g_next_thread_id > 0x00FFFFFFFFFFFFFFULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_OVERFLOW;
    }
    thread->used = QM_TRUE;
    thread->id = QM_KERNEL_THREAD_ID_BASE | g_next_thread_id++;
    thread->process_id = process;
    thread->priority = priority;
    thread->state = QM_TASK_NEW;
    thread->exit_code = 0;
    create_status = task_create_kernel_thread(entry, argument, priority,
                                              process, thread->id, &task_id);
    if (create_status != 0) {
        thread->used = QM_FALSE;
        thread->id = 0;
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NO_SPACE;
    }
    thread->scheduler_task_id = task_id;
    thread->joiner_task_id = TASK_INVALID_ID;
    thread->state = QM_TASK_READY;
    ++owner->thread_count;
    *out_id = thread->id;
    qm_spin_unlock_irqrestore(&g_thread_lock, flags);
    return QM_OK;
}

qm_status_t qm_thread_complete_task(qm_u32_t scheduler_task_id,
                                    int exit_code)
{
    struct kernel_thread_record *thread;
    uintptr_t flags = qm_spin_lock_irqsave(&g_thread_lock);
    thread = find_thread_by_task(scheduler_task_id);
    if (thread == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    if (thread->state == QM_TASK_EXITED || thread->state == QM_TASK_ZOMBIE) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_STATE;
    }
    thread->state = QM_TASK_EXITED;
    thread->exit_code = exit_code;
    {
        qm_u32_t joiner_task_id = thread->joiner_task_id;
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        if (joiner_task_id != TASK_INVALID_ID)
            (void)task_wake_task_pending(joiner_task_id);
    }
    return QM_OK;
}

qm_status_t qm_thread_exit(int exit_code)
{
    qm_u32_t task_id = task_current_id();
    qm_status_t status;
    if (task_id == TASK_INVALID_ID)
        return QM_ERR_STATE;
    status = qm_thread_complete_task(task_id, exit_code);
    if (status != QM_OK)
        return status;
    task_exit();
}

static qm_status_t qm_thread_consume_exit(qm_thread_id_t id,
                                           int *out_exit_code,
                                           qm_u32_t joining_task_id)
{
    struct kernel_thread_record *thread;
    struct kernel_process_record *owner;
    uintptr_t flags = qm_spin_lock_irqsave(&g_thread_lock);
    thread = find_thread(id);
    if (thread == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    if (thread->state != QM_TASK_EXITED && thread->state != QM_TASK_ZOMBIE) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_BUSY;
    }
    if (thread->joiner_task_id != TASK_INVALID_ID &&
        thread->joiner_task_id != joining_task_id) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_BUSY;
    }
    if (joining_task_id != TASK_INVALID_ID &&
        thread->joiner_task_id != joining_task_id) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_STATE;
    }
    *out_exit_code = thread->exit_code;
    owner = find_process(thread->process_id);
    if (owner != NULL && owner->thread_count != 0U)
        --owner->thread_count;
    thread->used = QM_FALSE;
    thread->id = 0U;
    thread->process_id = 0U;
    thread->scheduler_task_id = TASK_INVALID_ID;
    thread->joiner_task_id = TASK_INVALID_ID;
    thread->state = QM_TASK_ZOMBIE;
    thread->exit_code = 0;
    qm_spin_unlock_irqrestore(&g_thread_lock, flags);
    return QM_OK;
}

qm_status_t qm_thread_try_join(qm_thread_id_t id, int *out_exit_code)
{
    if (out_exit_code == NULL)
        return QM_ERR_INVALID;
    return qm_thread_consume_exit(id, out_exit_code, TASK_INVALID_ID);
}

qm_status_t qm_thread_join(qm_thread_id_t id, int *out_exit_code)
{
    struct kernel_thread_record *thread;
    qm_u32_t current_id;
    uintptr_t flags;
    qm_status_t status;

    if (out_exit_code == NULL)
        return QM_ERR_INVALID;
    current_id = task_current_id();
    if (current_id == TASK_INVALID_ID)
        return QM_ERR_STATE;

    flags = qm_spin_lock_irqsave(&g_thread_lock);
    thread = find_thread(id);
    if (thread == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    if (thread->scheduler_task_id == current_id) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_STATE;
    }
    if (thread->state == QM_TASK_EXITED || thread->state == QM_TASK_ZOMBIE) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return qm_thread_consume_exit(id, out_exit_code, TASK_INVALID_ID);
    }
    if (thread->joiner_task_id != TASK_INVALID_ID) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_BUSY;
    }
    thread->joiner_task_id = current_id;
    qm_spin_unlock_irqrestore(&g_thread_lock, flags);

    /* The scheduler resumes this task only after the target calls exit. */
    if (task_block_current() != 0) {
        flags = qm_spin_lock_irqsave(&g_thread_lock);
        thread = find_thread(id);
        if (thread != NULL && thread->joiner_task_id == current_id)
            thread->joiner_task_id = TASK_INVALID_ID;
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_STATE;
    }

    status = qm_thread_consume_exit(id, out_exit_code, current_id);
    return status;
}

qm_bool_t qm_scheduler_is_started(void)
{
    return task_scheduler_is_started() ? QM_TRUE : QM_FALSE;
}

qm_status_t qm_scheduler_yield(void)
{
    if (!task_scheduler_is_started())
        return QM_ERR_STATE;
    task_yield();
    return QM_OK;
}

qm_status_t qm_scheduler_block(qm_task_id_t id)
{
    struct kernel_thread_record *thread;
    uintptr_t flags = qm_spin_lock_irqsave(&g_thread_lock);
    thread = find_thread(id);
    if (thread == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    if (thread->scheduler_task_id != task_current_id()) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_BUSY;
    }
    qm_spin_unlock_irqrestore(&g_thread_lock, flags);
    return task_block_current() == 0 ? QM_OK : QM_ERR_STATE;
}

qm_status_t qm_scheduler_wake(qm_task_id_t id)
{
    struct kernel_thread_record *thread;
    qm_u32_t task_id;
    uintptr_t flags = qm_spin_lock_irqsave(&g_thread_lock);
    thread = find_thread(id);
    if (thread == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    task_id = thread->scheduler_task_id;
    qm_spin_unlock_irqrestore(&g_thread_lock, flags);
    return task_wake_task_pending(task_id) == 0 ? QM_OK : QM_ERR_STATE;
}

qm_status_t qm_task_query(qm_task_id_t id, qm_task_info_t *info)
{
    struct kernel_thread_record *thread;
    uintptr_t flags;
    if (info == NULL)
        return QM_ERR_INVALID;
    flags = qm_spin_lock_irqsave(&g_thread_lock);
    thread = find_thread(id);
    if (thread == NULL) {
        qm_spin_unlock_irqrestore(&g_thread_lock, flags);
        return QM_ERR_NOT_FOUND;
    }
    info->id = id;
    {
        task_state_t scheduler_state = task_get_state(thread->scheduler_task_id);
        switch (scheduler_state) {
        case TASK_READY:
            info->state = QM_TASK_READY;
            break;
        case TASK_RUNNING:
            info->state = QM_TASK_RUNNING;
            break;
        case TASK_BLOCKED:
            info->state = QM_TASK_BLOCKED;
            break;
        case TASK_DEAD:
            info->state = QM_TASK_EXITED;
            break;
        case TASK_UNUSED:
        default:
            info->state = thread->state;
            break;
        }
    }
    info->priority = thread->priority;
    info->flags = 0;
    info->runtime_ns = 0;
    qm_spin_unlock_irqrestore(&g_thread_lock, flags);
    return QM_OK;
}
