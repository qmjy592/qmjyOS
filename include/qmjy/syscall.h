#ifndef QMJY_SYSCALL_H
#define QMJY_SYSCALL_H

#include "types.h"
#include "error.h"

#define QM_SYSCALL_ABI_MAJOR 1U
#define QM_SYSCALL_ABI_MINOR 0U

/* Initial x86_64 syscall ABI. Console write is restricted to fd 1 and 2. */
#define QM_SYSCALL_TEST_EXIT 1U
#define QM_SYSCALL_TEST_ECHO 2U
#define QM_SYSCALL_WRITE 3U
#define QM_SYSCALL_GETPID 4U
#define QM_SYSCALL_YIELD 5U
#define QM_SYSCALL_SLEEP 6U
#define QM_SYSCALL_SPAWN 7U
#define QM_SYSCALL_WAIT 8U
#define QM_SYSCALL_WRITE_MAX 128U
#define QM_SYSCALL_PROCESS_NAME_MAX 32U
#define QM_SYSCALL_SPAWN_MAX_ELF_SIZE (512U * 1024U)
#define QM_SYSCALL_SLEEP_MAX_TICKS 60000U
#define QM_SYSCALL_WAIT_MAX_TICKS 60000U

typedef qm_u64_t qm_syscall_number_t;
typedef qm_s64_t qm_syscall_result_t;

typedef struct qm_syscall_context {
    qm_u64_t number;
    qm_u64_t arguments[6];

    qm_u64_t user_instruction_pointer;
    qm_u64_t user_stack_pointer;

    qm_u64_t flags;
} qm_syscall_context_t;

typedef qm_syscall_result_t (*qm_syscall_handler_t)(
    const qm_syscall_context_t *context
);

qm_status_t qm_syscall_register(
    qm_syscall_number_t number,
    qm_syscall_handler_t handler
);

qm_syscall_result_t qm_syscall_dispatch(
    const qm_syscall_context_t *context
);

#endif
