#include "qmjy/user_access.h"

#include <stdint.h>

#ifndef VM_HOST_TEST
extern int qm_x86_64_copy_from_user_raw(void *kernel_destination,
                                        const void *user_source,
                                        qm_size_t length);
extern int qm_x86_64_copy_to_user_raw(void *user_destination,
                                      const void *kernel_source,
                                      qm_size_t length);
extern char qm_usercopy_from_fault_start[];
extern char qm_usercopy_from_fault_end[];
extern char qm_usercopy_from_fault_fixup[];
extern char qm_usercopy_to_fault_start[];
extern char qm_usercopy_to_fault_end[];
extern char qm_usercopy_to_fault_fixup[];
#endif

#ifdef VM_HOST_TEST
/* Host tests model user virtual memory through the page-table backend. */
static qm_status_t host_copy_user(const vm_address_space_t *space,
                                  qm_u64_t user_address,
                                  void *kernel_buffer,
                                  qm_size_t length,
                                  int to_user)
{
    qm_size_t copied = 0;
    while (copied < length) {
        qm_u64_t current = user_address + (qm_u64_t)copied;
        qm_u64_t page = current & ~(VM_PAGE_SIZE - 1U);
        qm_u64_t physical = 0;
        qm_u64_t flags = 0;
        qm_size_t offset = (qm_size_t)(current & (VM_PAGE_SIZE - 1U));
        qm_size_t chunk = (qm_size_t)VM_PAGE_SIZE - offset;
        qm_u8_t *physical_bytes;
        qm_u8_t *kernel_bytes = (qm_u8_t *)kernel_buffer;
        qm_size_t i;
        if (chunk > length - copied)
            chunk = length - copied;
        if (vm_address_space_query_page(space, page, &physical, &flags) != VM_OK ||
            !(flags & VM_PRESENT) || !(flags & VM_USER) ||
            (to_user && !(flags & VM_WRITE)))
            return QM_ERR_PERMISSION;
        physical_bytes = (qm_u8_t *)(uintptr_t)(physical + offset);
        for (i = 0; i < chunk; ++i) {
            if (to_user)
                physical_bytes[i] = kernel_bytes[copied + i];
            else
                kernel_bytes[copied + i] = physical_bytes[i];
        }
        copied += chunk;
    }
    return QM_OK;
}
#endif

/* QM_USERCOPY_R1_20261121: the fault range is half-open [start, end). */
int qm_usercopy_fixup_kernel_page_fault(qm_x86_64_trap_frame_t *frame,
                                        qm_u64_t fault_start,
                                        qm_u64_t fault_end,
                                        qm_u64_t fixup_rip)
{
    if (frame == NULL || frame->vector != 14U ||
        (frame->cs & 3U) != 0U || fault_start == 0 ||
        fault_start >= fault_end || fixup_rip == 0)
        return 0;
    if (frame->rip < fault_start || frame->rip >= fault_end)
        return 0;
    /* The assembly fixup sets EAX after iretq resumes at fixup_rip. */
    frame->rip = fixup_rip;
    return 1;
}

int qm_usercopy_handle_page_fault(qm_x86_64_trap_frame_t *frame)
{
#ifndef VM_HOST_TEST
    if (qm_usercopy_fixup_kernel_page_fault(
            frame,
            (qm_u64_t)(uintptr_t)qm_usercopy_from_fault_start,
            (qm_u64_t)(uintptr_t)qm_usercopy_from_fault_end,
            (qm_u64_t)(uintptr_t)qm_usercopy_from_fault_fixup))
        return 1;
    if (qm_usercopy_fixup_kernel_page_fault(
            frame,
            (qm_u64_t)(uintptr_t)qm_usercopy_to_fault_start,
            (qm_u64_t)(uintptr_t)qm_usercopy_to_fault_end,
            (qm_u64_t)(uintptr_t)qm_usercopy_to_fault_fixup))
        return 1;
#else
    (void)frame;
#endif
    return 0;
}

qm_status_t qm_user_range_check(const vm_address_space_t *space,
                                qm_u64_t user_address,
                                qm_size_t length,
                                int write_access)
{
    qm_u64_t end;
    qm_u64_t page;
    qm_u64_t last_page;

    if (space == NULL || write_access < 0 || write_access > 1)
        return QM_ERR_INVALID;
    if (user_address < VM_USER_MIN_VA || user_address >= VM_USER_MAX_VA)
        return QM_ERR_PERMISSION;
    if (length == 0)
        return QM_OK;
    if ((qm_u64_t)length > UINT64_MAX - user_address)
        return QM_ERR_OVERFLOW;
    end = user_address + (qm_u64_t)length;
    if (end <= user_address || end > VM_USER_MAX_VA)
        return QM_ERR_RANGE;

    page = user_address & ~(VM_PAGE_SIZE - 1U);
    last_page = (end - 1U) & ~(VM_PAGE_SIZE - 1U);
    for (;;) {
        qm_u64_t physical;
        qm_u64_t flags;
        int status = vm_address_space_query_page(space, page,
                                                  &physical, &flags);
        (void)physical;
        if (status != VM_OK || !(flags & VM_PRESENT) || !(flags & VM_USER))
            return QM_ERR_PERMISSION;
        if (write_access && !(flags & VM_WRITE))
            return QM_ERR_PERMISSION;
        if (page == last_page)
            break;
        if (page > UINT64_MAX - VM_PAGE_SIZE)
            return QM_ERR_OVERFLOW;
        page += VM_PAGE_SIZE;
    }
    return QM_OK;
}

qm_status_t qm_copy_from_user(const vm_address_space_t *space,
                              void *kernel_destination,
                              qm_u64_t user_source,
                              qm_size_t length)
{
    qm_status_t status;

    if (kernel_destination == NULL && length != 0)
        return QM_ERR_INVALID;
    if (vm_current_root_physical() == 0 || space == NULL ||
        vm_current_root_physical() != space->root_physical)
        return QM_ERR_STATE;
    status = qm_user_range_check(space, user_source, length, 0);
    if (status != QM_OK)
        return status;
#ifdef VM_HOST_TEST
    return host_copy_user(space, user_source, kernel_destination, length, 0);
#else
    /* A #PF in the assembly span returns here as QM_ERR_PERMISSION, not panic. */
    return qm_x86_64_copy_from_user_raw(
               kernel_destination, (const void *)(uintptr_t)user_source,
               length) == 0 ? QM_OK : QM_ERR_PERMISSION;
#endif
}

qm_status_t qm_copy_to_user(const vm_address_space_t *space,
                            qm_u64_t user_destination,
                            const void *kernel_source,
                            qm_size_t length)
{
    qm_status_t status;

    if (kernel_source == NULL && length != 0)
        return QM_ERR_INVALID;
    if (vm_current_root_physical() == 0 || space == NULL ||
        vm_current_root_physical() != space->root_physical)
        return QM_ERR_STATE;
    status = qm_user_range_check(space, user_destination, length, 1);
    if (status != QM_OK)
        return status;
#ifdef VM_HOST_TEST
    return host_copy_user(space, user_destination, (void *)kernel_source,
                          length, 1);
#else
    return qm_x86_64_copy_to_user_raw(
               (void *)(uintptr_t)user_destination, kernel_source,
               length) == 0 ? QM_OK : QM_ERR_PERMISSION;
#endif
}

qm_status_t qm_usercopy_fault_self_test(void)
{
#ifdef VM_HOST_TEST
    return QM_ERR_NOT_SUPPORTED;
#else
    qm_u8_t sink = 0;
    const qm_u8_t source = 0xA5U;
    qm_u64_t physical = 0;
    qm_u64_t flags = 0;
    const qm_u64_t probe = VM_USER_MAX_VA - VM_PAGE_SIZE;
    int query_status;

    if (vm_root_physical() == 0 ||
        vm_current_root_physical() != vm_root_physical())
        return QM_ERR_STATE;

    /* This upper-half user-range page must be absent from the kernel root. */
    query_status = vm_query_page(probe, &physical, &flags);
    if (query_status == VM_OK)
        return QM_ERR_BUSY;
    if (query_status != VM_ERR_NOT_MAPPED)
        return QM_ERR_RANGE;

    /* Require a recoverable supervisor read fault inside copy_from_user. */
    if (qm_x86_64_copy_from_user_raw(
            &sink, (const void *)(uintptr_t)probe, 1U) == 0)
        return QM_ERR_CORRUPT;

    /* Require the same recovery for a supervisor write fault. */
    if (qm_x86_64_copy_to_user_raw(
            (void *)(uintptr_t)probe, &source, 1U) == 0)
        return QM_ERR_CORRUPT;

    return QM_OK;
#endif
}
