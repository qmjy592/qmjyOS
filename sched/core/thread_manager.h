#ifndef QMJY_THREAD_MANAGER_INTERNAL_H
#define QMJY_THREAD_MANAGER_INTERNAL_H

#include "qmjy/task.h"
#include <stdint.h>

/* Internal completion hook called before a scheduler task leaves its stack. */
qm_status_t qm_thread_complete_task(uint32_t scheduler_task_id,
                                    int exit_code);

#endif
