#ifndef QMJY_PROCESS_RUNTIME_H
#define QMJY_PROCESS_RUNTIME_H

#include "qmjy/process.h"
#include "paging.h"

#define QM_PROCESS_RUNTIME_MAX 8U
#define QM_PROCESS_RUNTIME_MAX_PAGES 128U
#define QM_PROCESS_RUNTIME_STACK_TOP VM_USER_MAX_VA

/*
 * Bounded first-generation process runtime.
 * Each process owns a private PML4, up to 128 user frames (512 KiB),
 * one user stack page, and the frames backing its validated ELF segments.
 */
typedef struct qm_process_runtime_info {
    qm_process_handle_t id;
    qm_u64_t root_physical;
    qm_u64_t entry;
    qm_u64_t user_stack_pointer;
    qm_u32_t owned_page_count;
    qm_process_state_t state;
} qm_process_runtime_info_t;

qm_status_t qm_process_runtime_init(void);
qm_status_t qm_process_runtime_load(const char *name,
                                    const void *elf_bytes,
                                    qm_size_t elf_size,
                                    qm_process_handle_t *out_id);
qm_status_t qm_process_runtime_query(qm_process_handle_t id,
                                     qm_process_runtime_info_t *out_info);
qm_status_t qm_process_runtime_query_page(qm_process_handle_t id,
                                          qm_u64_t virtual_address,
                                          qm_u64_t *physical_address,
                                          qm_u64_t *flags);
qm_status_t qm_process_runtime_user_range_check(qm_process_handle_t id,
                                                qm_u64_t user_address,
                                                qm_size_t length,
                                                int write_access);
/* Copy only from the currently active process address space. */
qm_status_t qm_process_runtime_copy_from_user(void *kernel_destination,
                                             qm_u64_t user_source,
                                             qm_size_t length);
qm_status_t qm_process_runtime_copy_to_user(qm_u64_t user_destination,
                                           const void *kernel_source,
                                           qm_size_t length);
/* First failing invariant when a CPL3 return context is rejected. */
typedef enum qm_process_runtime_context_reason {
    QM_PROCESS_CONTEXT_VALID = 0,
    QM_PROCESS_CONTEXT_NO_ACTIVE_RECORD = 1,
    QM_PROCESS_CONTEXT_BAD_FLAGS_OR_STACK_RANGE = 2,
    QM_PROCESS_CONTEXT_BAD_RECORD = 3,
    QM_PROCESS_CONTEXT_CR3_MISMATCH = 4,
    QM_PROCESS_CONTEXT_RIP_NOT_EXECUTABLE_USER = 5,
    QM_PROCESS_CONTEXT_RSP_NOT_WRITABLE_USER = 6
} qm_process_runtime_context_reason_t;

/* Validate CPL3 return state; the _ex form also reports the first failure. */
qm_status_t qm_process_runtime_validate_user_context_ex(
    qm_u64_t user_rip, qm_u64_t user_rsp, qm_u64_t user_rflags,
    qm_process_runtime_context_reason_t *out_reason);
qm_status_t qm_process_runtime_validate_user_context(qm_u64_t user_rip,
                                                     qm_u64_t user_rsp,
                                                     qm_u64_t user_rflags);
/* Parent/child accounting for the bounded spawn/wait syscall lifecycle. */
qm_status_t qm_process_runtime_set_parent(qm_process_handle_t child,
                                          qm_process_handle_t parent);
qm_status_t qm_process_runtime_cancel_child(qm_process_handle_t child);
qm_status_t qm_process_runtime_wait(qm_process_handle_t parent,
                                    qm_process_handle_t child,
                                    qm_s32_t *out_exit_code);
qm_status_t qm_process_runtime_activate(qm_process_handle_t id);
/* Switch the active runtime to id, or to the shared kernel root when id is 0. */
qm_status_t qm_process_runtime_switch(qm_process_handle_t id);
/*
 * Retire the current user record because the owning CPU is switching to a
 * kernel task.  The process state is left alone: a preempted process is still
 * RUNNING from the process layer's point of view, its task is simply not
 * executing.  Only the CPU that owns the record (the BSP, which is the only
 * CPU user tasks are allowed on) may call this.
 */
qm_status_t qm_process_runtime_leave_kernel(void);
qm_status_t qm_process_runtime_block_current(void);
qm_status_t qm_process_runtime_wake(qm_process_handle_t id);
qm_status_t qm_process_runtime_exit_current(qm_s32_t exit_code);
/* Convert a CPL3 architectural exception vector into an isolated process exit. */
qm_status_t qm_process_runtime_fault_current(qm_u32_t exception_vector);
qm_status_t qm_process_runtime_terminate(qm_process_handle_t id,
                                         qm_s32_t exit_code);
qm_status_t qm_process_runtime_reap(qm_process_handle_t id);

#endif
