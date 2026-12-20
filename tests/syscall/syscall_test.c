#include "qmjy/syscall.h"
#include <assert.h>
#include <stdio.h>

static qm_syscall_result_t add_handler(const qm_syscall_context_t *ctx)
{
    return (qm_syscall_result_t)(ctx->arguments[0] + ctx->arguments[1]);
}

static qm_syscall_result_t return_first_argument(
    const qm_syscall_context_t *ctx)
{
    return (qm_syscall_result_t)ctx->arguments[0];
}

int main(void)
{
    qm_syscall_context_t ctx = {0};
    assert(qm_syscall_register(3, add_handler) == QM_OK);
    assert(qm_syscall_register(3, add_handler) == QM_ERR_EXISTS);
    assert(qm_syscall_register(4, NULL) == QM_ERR_INVALID);
    assert(qm_syscall_register(128, add_handler) == QM_ERR_RANGE);
    assert(QM_SYSCALL_ABI_MAJOR == 1U);
    assert(QM_SYSCALL_TEST_EXIT == 1U && QM_SYSCALL_TEST_ECHO == 2U);
    assert(QM_SYSCALL_WRITE == 3U && QM_SYSCALL_GETPID == 4U);
    assert(QM_SYSCALL_YIELD == 5U && QM_SYSCALL_SLEEP == 6U);
    assert(QM_SYSCALL_SPAWN == 7U);
    assert(qm_syscall_register(QM_SYSCALL_GETPID, return_first_argument) == QM_OK);
    assert(qm_syscall_register(QM_SYSCALL_YIELD, return_first_argument) == QM_OK);
    assert(qm_syscall_register(QM_SYSCALL_SLEEP, return_first_argument) == QM_OK);
    assert(qm_syscall_register(QM_SYSCALL_SPAWN, return_first_argument) == QM_OK);

    ctx.number = 3;
    ctx.arguments[0] = 19;
    ctx.arguments[1] = 23;
    assert(qm_syscall_dispatch(&ctx) == 42);

    ctx.number = QM_SYSCALL_GETPID;
    ctx.arguments[0] = 99U;
    assert(qm_syscall_dispatch(&ctx) == 99);
    ctx.number = QM_SYSCALL_YIELD;
    assert(qm_syscall_dispatch(&ctx) == 99);
    ctx.number = QM_SYSCALL_SLEEP;
    assert(qm_syscall_dispatch(&ctx) == 99);
    ctx.number = QM_SYSCALL_SPAWN;
    assert(qm_syscall_dispatch(&ctx) == 99);
    ctx.number = 8U;
    assert(qm_syscall_dispatch(&ctx) == QM_ERR_NOT_SUPPORTED);
    ctx.number = 128;
    assert(qm_syscall_dispatch(&ctx) == QM_ERR_RANGE);
    assert(qm_syscall_dispatch(NULL) == QM_ERR_INVALID);

    puts("System-call ABI v1 registry and dispatch tests: PASS");
    return 0;
}
