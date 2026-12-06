#ifndef QMJY_USER_ACCESS_H
#define QMJY_USER_ACCESS_H

#include "paging.h"
#include "qmjy/types.h"
#include "qmjy/error.h"
#include "qmjy/x86_64_trap.h"

/* QM_USERCOPY_R1_20261121 */
/* Fix up only a supervisor #PF whose RIP lies inside a faultable copy span. */
int qm_usercopy_fixup_kernel_page_fault(qm_x86_64_trap_frame_t *frame,
                                        qm_u64_t fault_start,
                                        qm_u64_t fault_end,
                                        qm_u64_t fixup_rip);
int qm_usercopy_handle_page_fault(qm_x86_64_trap_frame_t *frame);
qm_status_t qm_usercopy_fault_self_test(void);

/* Validate every page in a user range before any kernel-side dereference. */
qm_status_t qm_user_range_check(const vm_address_space_t *space,
                                qm_u64_t user_address,
                                qm_size_t length,
                                int write_access);

/* Copy helpers require the supplied address space to be the active CR3.
 * A late hardware fault returns QM_ERR_PERMISSION; callers must discard
 * destination/output buffers after an error because a copy may be partial.
 */
qm_status_t qm_copy_from_user(const vm_address_space_t *space,
                              void *kernel_destination,
                              qm_u64_t user_source,
                              qm_size_t length);
qm_status_t qm_copy_to_user(const vm_address_space_t *space,
                            qm_u64_t user_destination,
                            const void *kernel_source,
                            qm_size_t length);

#endif
