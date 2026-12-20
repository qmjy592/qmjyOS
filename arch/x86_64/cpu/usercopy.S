.section .text
.code64

/* int raw(void *destination, const void *source, size_t length); */
.global qm_x86_64_copy_from_user_raw
.type qm_x86_64_copy_from_user_raw, @function
qm_x86_64_copy_from_user_raw:
    xorl %eax, %eax
    testq %rdx, %rdx
    jz .Lcopy_from_done
    movq %rdx, %rcx
    cld
.global qm_usercopy_from_fault_start
qm_usercopy_from_fault_start:
    rep movsb
.global qm_usercopy_from_fault_end
qm_usercopy_from_fault_end:
.Lcopy_from_done:
    ret
.global qm_usercopy_from_fault_fixup
qm_usercopy_from_fault_fixup:
    movl $1, %eax
    ret
.size qm_x86_64_copy_from_user_raw, .-qm_x86_64_copy_from_user_raw

.global qm_x86_64_copy_to_user_raw
.type qm_x86_64_copy_to_user_raw, @function
qm_x86_64_copy_to_user_raw:
    xorl %eax, %eax
    testq %rdx, %rdx
    jz .Lcopy_to_done
    movq %rdx, %rcx
    cld
.global qm_usercopy_to_fault_start
qm_usercopy_to_fault_start:
    rep movsb
.global qm_usercopy_to_fault_end
qm_usercopy_to_fault_end:
.Lcopy_to_done:
    ret
.global qm_usercopy_to_fault_fixup
qm_usercopy_to_fault_fixup:
    movl $1, %eax
    ret
.size qm_x86_64_copy_to_user_raw, .-qm_x86_64_copy_to_user_raw

.section .note.GNU-stack,"",@progbits
