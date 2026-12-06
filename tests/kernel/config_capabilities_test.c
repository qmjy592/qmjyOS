#include "qmjy/config.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
    assert(QMjy_SMP_ENABLED == 0);
    assert(QMjy_PREEMPTION_ENABLED == 0);
#if defined(QMjy_ARCH_X86_64)
    assert(QMjy_FIXED_RING0_PIT_PREEMPTION_ENABLED == 1);
#else
    assert(QMjy_FIXED_RING0_PIT_PREEMPTION_ENABLED == 0);
#endif
    puts("Kernel capability defaults: PASS (SMP/full preemption disabled until complete)");
    return 0;
}
