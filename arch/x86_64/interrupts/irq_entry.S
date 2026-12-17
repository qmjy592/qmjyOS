.section .text
.code64

.extern irq_handler

.global irq0
irq0:
    pushq $0
    pushq $32
    jmp irq_common

.global irq1
irq1:
    pushq $0
    pushq $33
    jmp irq_common

.global lapic_timer_entry
lapic_timer_entry:
    pushq $0
    pushq $64
    jmp irq_common

.global lapic_spurious_entry
lapic_spurious_entry:
    pushq $0
    pushq $255
    jmp irq_common

.global lapic_test_ipi_entry
lapic_test_ipi_entry:
    pushq $0
    pushq $241
    jmp irq_common

/*
 * Reschedule IPI: 0xF2 (242).  The IDT default for this vector is
 * isr_unexpected_242; idt_init() overrides it with this entry.  Without both
 * halves a reschedule IPI panics the target CPU (observed as
 * "Exception: Unknown / Vector: 0x...F2" with RIP parked in the AP wait loop).
 */
.global lapic_resched_entry
lapic_resched_entry:
    pushq $0
    pushq $242
    jmp irq_common

irq_common:
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %rbp
    push %r8
    push %r9
    push %r10
    push %r11
    push %r12
    push %r13
    push %r14
    push %r15

    mov 120(%rsp), %rdi
    mov 144(%rsp), %rsi  /* interrupted CS: CPL3 means TSS.RSP0 was used */

    /* Preserve the original interrupt frame. */
    mov %rsp, %r12

    /* Align stack and satisfy the SysV ABI. */
    andq $-16, %rsp

    /* C functions must execute with DF clear. */
    cld
    call irq_handler

    /* Restore the original interrupt stack. */
    mov %r12, %rsp

    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %r11
    pop %r10
    pop %r9
    pop %r8
    pop %rbp
    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax

    add $16, %rsp
    iretq
