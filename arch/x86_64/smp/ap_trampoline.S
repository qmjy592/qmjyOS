/*
 * qmjyOS SIPI trampoline.
 *
 * The BSP copies this section to physical 0x8000 and the startup parameters
 * to physical 0x7000.  The SIPI vector is 0x08, because vector * 4096 is
 * the physical entry address.  This code is deliberately position-independent
 * except for the fixed low-memory handshake addresses documented in C.
 */
.section .text.ap_trampoline,"ax"
.align 16
.code16
.global qm_ap_trampoline_start
.global qm_ap_trampoline_end
.type qm_ap_trampoline_start, @object

qm_ap_trampoline_start:
    cli
    cld

    xorw %ax, %ax
    movw %ax, %ds

    /* The GDTR is at physical 0x8020; initialize the full 32-bit pointer. */
    movl $0x8020, %esi
    lgdtl (%esi)

    movl %cr0, %eax
    orb $1, %al
    movl %eax, %cr0

    .byte 0xea
    .word 0x8040
    .word 0x08

.org 0x20
qm_ap_gdt16_ptr:
    .word qm_ap_gdt16_end - qm_ap_gdt16 - 1
    .long 0x8028

.org 0x28
qm_ap_gdt16:
    .quad 0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
qm_ap_gdt16_end:

.code32
.align 16
qm_ap_protected32:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    /* Load the 64-bit GDT pointer before enabling paging. */
    movl $0x8088, %eax
    lgdtl (%eax)

    movl 0x7010, %eax
    movl %eax, %cr3

    movl %cr4, %eax
    orl $(1 << 5), %eax
    movl %eax, %cr4

    movl $0xC0000080, %ecx
    rdmsr
    orl $(1 << 8), %eax
    wrmsr

    movl %cr0, %eax
    orl $0x80010000, %eax
    movl %eax, %cr0

    .byte 0xea
    .long 0x80b0
    .word 0x08

.align 8
qm_ap_gdt64_ptr:
    .word qm_ap_gdt64_end - qm_ap_gdt64 - 1
    .long 0x8090

.align 8
qm_ap_gdt64:
    .quad 0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
qm_ap_gdt64_end:

.code64
.align 16
qm_ap_long64:
    movl $0x1b, %ecx
    rdmsr
    orl $(1 << 11), %eax
    wrmsr

    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb qm_ap_nx_setup_done
    movl $0x80000001, %eax
    cpuid
    btl $20, %edx
    jnc qm_ap_nx_setup_done
    movl $0xC0000080, %ecx
    rdmsr
    orl $(1 << 11), %eax
    wrmsr
qm_ap_nx_setup_done:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    movq $0x7000, %rdi
    movq 56(%rdi), %rsp
    andq $-16, %rsp
    subq $8, %rsp
    movq $0, (%rsp)
    xorq %rbp, %rbp
    movq 32(%rdi), %rax
    testq %rax, %rax
    jz qm_ap_trampoline_halt
    jmpq *%rax

qm_ap_trampoline_halt:
    cli
1:
    hlt
    jmp 1b

.align 16
qm_ap_trampoline_end:
