#include "qmjy/user_access.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
    qm_x86_64_trap_frame_t frame = {0};

    /* Only supervisor page faults inside the registered copy instruction fix up. */
    frame.vector = 14U;
    frame.cs = 0x08U;
    frame.rip = 0x1000U;
    frame.rax = 0x55AAU;
    assert(qm_usercopy_fixup_kernel_page_fault(
               &frame, 0x1000U, 0x1010U, 0x2000U) == 1);
    assert(frame.rip == 0x2000U);
    /* EAX is set by the assembly fixup after iretq, not by the C handler. */
    assert(frame.rax == 0x55AAU);

    frame.rip = 0x1010U; /* end is exclusive */
    assert(qm_usercopy_fixup_kernel_page_fault(
               &frame, 0x1000U, 0x1010U, 0x2000U) == 0);
    assert(frame.rip == 0x1010U);

    frame.rip = 0x1008U;
    frame.cs = 0x1BU; /* CPL3 page faults are handled by process-fault logic. */
    assert(qm_usercopy_fixup_kernel_page_fault(
               &frame, 0x1000U, 0x1010U, 0x2000U) == 0);

    frame.cs = 0x08U;
    frame.vector = 13U; /* #GP is not a copy-page-fault fixup. */
    assert(qm_usercopy_fixup_kernel_page_fault(
               &frame, 0x1000U, 0x1010U, 0x2000U) == 0);

    frame.vector = 14U;
    assert(qm_usercopy_fixup_kernel_page_fault(
               &frame, 0x1000U, 0x1000U, 0x2000U) == 0);
    assert(qm_usercopy_fixup_kernel_page_fault(
               NULL, 0x1000U, 0x1010U, 0x2000U) == 0);

    puts("Fault-safe user-copy exception fixup tests: PASS");
    return 0;
}
