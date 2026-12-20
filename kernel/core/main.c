#include "serial.h"
#include "idt.h"
#include "pic.h"
#include "timer.h"
#include "task.h"
#include "paging.h"
#include "memory.h"
#include "qmjy/heap.h"
#include "qmjy/kernel.h"
#include "qmjy/syscall.h"
#include "qmjy/x86_64_trap.h"
#include "qmjy/syscall_x86_64.h"
#include "qmjy/process_runtime.h"
#include "qmjy/user_access.h"
#include "qmjy/smp.h"
#include "../../arch/x86_64/cpu/descriptor_tables.h"
#include "../../arch/x86_64/smp/ap_startup.h"
#include "../../arch/x86_64/smp/acpi_madt.h"
#include "../../arch/x86_64/apic/lapic.h"
#include "../../fs/core/fs_init.h"
#include "../../fs/qfs/qfs.h"
#include "../../fs/partition/mbr.h"
#include "../../drivers/block/ide_pio.h"
#include "../../drivers/storage/pci_ide.h"
#include <stdint.h>
#include <stddef.h>

static void serial_put_hex32(uint32_t value);

// 用户态测试代码：尝试执行特权指令 cli
void user_code(void) {
    __asm__ volatile("cli");
    while(1);
}

// 从 Ring 0 跳转到 Ring 3
void enter_user_mode(void (*user_func)(void)) {
    static uint64_t user_stack[1024];
    uint64_t *sp = &user_stack[1024];
    sp = (uint64_t *)((uint64_t)sp & ~0xF); // 16字节对齐
    uint64_t user_rsp = (uint64_t)sp;

    // 严格按顺序压入 iretq 需要的 5 个值
    // SS = 0x18 | 3 = 0x1B (用户数据段，RPL=3)
    *(--sp) = 0x1B;
    // 先计算用户态 RSP，再压入，避免同一表达式中修改并读取 sp。
    *(--sp) = user_rsp;
    // RFLAGS = 0x202 (IF=1, bit1=1)
    *(--sp) = 0x202;
    // CS = 0x20 | 3 = 0x23 (用户代码段，RPL=3)
    *(--sp) = 0x23;
    // RIP = 用户函数入口
    *(--sp) = (uint64_t)user_func;

    __asm__ volatile(
        "mov %0, %%rsp\n"
        "iretq\n"
        :: "r"(sp) : "memory"
    );
}

extern char __kernel64_start, __kernel64_end;
extern void _start64(void);
extern uint8_t qm_ap_trampoline_start[];
extern uint8_t qm_ap_trampoline_end[];



/* -------------------------------------------------
 * Ring 3 isolated address space test
 * ------------------------------------------------- */

#define RING3_CODE_VA  0x0000000040000000ULL
#define RING3_ELF_OFFSET 0x1000U
#define RING3_ELF_CAPACITY (RING3_ELF_OFFSET + MM_PAGE_SIZE)

extern void ring3_enter(uint64_t user_rsp, uint64_t user_rip);
extern char user_blob_start[];
extern char user_blob_end[];

struct ring3_elf64_header {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} __attribute__((packed));

struct ring3_elf64_program_header {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t virtual_address;
    uint64_t physical_address;
    uint64_t file_size;
    uint64_t memory_size;
    uint64_t alignment;
} __attribute__((packed));

static uint8_t g_ring3_elf_file[RING3_ELF_CAPACITY]
    __attribute__((aligned(16)));

#define RING3_USER_PROCESS_COUNT 2U
static qm_process_handle_t g_ring3_process_ids[RING3_USER_PROCESS_COUNT];
static qm_process_runtime_info_t
    g_ring3_process_info[RING3_USER_PROCESS_COUNT];

static size_t ring3_build_elf_image(void)
{
    struct ring3_elf64_header *header =
        (struct ring3_elf64_header *)(void *)g_ring3_elf_file;
    struct ring3_elf64_program_header *program;
    const size_t code_size = (size_t)(user_blob_end - user_blob_start);
    size_t i;

    if (code_size == 0 || code_size > MM_PAGE_SIZE ||
        RING3_ELF_OFFSET + code_size > sizeof(g_ring3_elf_file))
        return 0;

    for (i = 0; i < sizeof(g_ring3_elf_file); ++i)
        g_ring3_elf_file[i] = 0;

    header->ident[0] = 0x7F;
    header->ident[1] = 'E';
    header->ident[2] = 'L';
    header->ident[3] = 'F';
    header->ident[4] = 2; /* ELFCLASS64 */
    header->ident[5] = 1; /* little-endian */
    header->ident[6] = 1; /* current ELF version */
    header->type = 2;     /* ET_EXEC */
    header->machine = 62; /* EM_X86_64 */
    header->version = 1;
    header->entry = RING3_CODE_VA;
    header->phoff = sizeof(*header);
    header->ehsize = sizeof(*header);
    header->phentsize = sizeof(*program);
    header->phnum = 1;

    program = (struct ring3_elf64_program_header *)(void *)(
        g_ring3_elf_file + header->phoff);
    program->type = 1; /* PT_LOAD */
    program->flags = 4U | 1U; /* PF_R | PF_X; never writable+executable */
    program->offset = RING3_ELF_OFFSET;
    program->virtual_address = RING3_CODE_VA;
    program->physical_address = 0;
    program->file_size = code_size;
    program->memory_size = code_size;
    program->alignment = MM_PAGE_SIZE;

    for (i = 0; i < code_size; ++i)
        g_ring3_elf_file[RING3_ELF_OFFSET + i] =
            (uint8_t)user_blob_start[i];
    return RING3_ELF_OFFSET + code_size;
}

/*
 * The probe now follows the real ELF -> process -> private CR3 -> CPL3 path.
 * Ordinary syscalls round-trip through a saved trap frame and IRETQ. The
 * exit handler switches back to the kernel root before restoring the saved
 * Ring 0 continuation.
 */
static qm_syscall_result_t syscall_test_exit(
    const qm_syscall_context_t *context)
{
    serial_puts("[Ring 3 DEBUG] Exit handler entered.\n");

    if (context == NULL || context->number != QM_SYSCALL_TEST_EXIT)
        return QM_ERR_INVALID;
    if (qm_process_runtime_exit_current((qm_s32_t)context->arguments[0]) != QM_OK)
        return QM_ERR_STATE;
    serial_puts("[Ring 3] Process exit accepted; kernel CR3 restored.\n");
    return QM_OK;
}

static qm_syscall_result_t syscall_test_echo(
    const qm_syscall_context_t *context)
{
    if (context == NULL || context->number != QM_SYSCALL_TEST_ECHO)
        return QM_ERR_INVALID;
    return (qm_syscall_result_t)context->arguments[0];
}

/* First pointer-taking syscall: bounded stdout/stderr write via safe copy. */
static qm_syscall_result_t syscall_write(
    const qm_syscall_context_t *context)
{
    char buffer[QM_SYSCALL_WRITE_MAX];
    qm_u64_t fd;
    qm_u64_t user_buffer;
    qm_u64_t length;
    qm_status_t status;
    qm_u64_t i;

    if (context == NULL || context->number != QM_SYSCALL_WRITE)
        return QM_ERR_INVALID;

    fd = context->arguments[0];
    user_buffer = context->arguments[1];
    length = context->arguments[2];

    if (fd != 1U && fd != 2U)
        return QM_ERR_NOT_SUPPORTED;
    if (length > QM_SYSCALL_WRITE_MAX)
        return QM_ERR_RANGE;
    if (length == 0)
        return 0;

    status = qm_process_runtime_copy_from_user(
        buffer, user_buffer, (size_t)length);
    if (status != QM_OK)
        return status;

    for (i = 0; i < length; ++i)
        serial_putc(buffer[i]);
    return (qm_syscall_result_t)length;
}


static qm_syscall_result_t syscall_getpid(
    const qm_syscall_context_t *context)
{
    uint64_t process_id;
    if (context == NULL || context->number != QM_SYSCALL_GETPID)
        return QM_ERR_INVALID;
    process_id = task_current_process_id();
    return process_id != 0 ? (qm_syscall_result_t)process_id :
                            (qm_syscall_result_t)QM_ERR_PERMISSION;
}

static qm_syscall_result_t syscall_yield(
    const qm_syscall_context_t *context)
{
    if (context == NULL || context->number != QM_SYSCALL_YIELD)
        return QM_ERR_INVALID;
    if (task_current_process_id() == 0)
        return QM_ERR_PERMISSION;
    task_yield();
    return 0;
}

static qm_syscall_result_t syscall_sleep(
    const qm_syscall_context_t *context)
{
    uint64_t ticks;
    if (context == NULL || context->number != QM_SYSCALL_SLEEP)
        return QM_ERR_INVALID;
    if (task_current_process_id() == 0)
        return QM_ERR_PERMISSION;
    ticks = context->arguments[0];
    if (ticks > QM_SYSCALL_SLEEP_MAX_TICKS)
        return QM_ERR_RANGE;
    return task_sleep_current(ticks) == 0 ? 0 : QM_ERR_STATE;
}

static qm_syscall_result_t syscall_spawn(
    const qm_syscall_context_t *context)
{
    char process_name[QM_SYSCALL_PROCESS_NAME_MAX];
    void *elf_copy;
    qm_process_handle_t process_id = 0;
    uint64_t name_address;
    uint64_t elf_address;
    uint64_t elf_size;
    uint32_t task_id;
    qm_status_t status;
    size_t i;

    if (context == NULL || context->number != QM_SYSCALL_SPAWN)
        return QM_ERR_INVALID;
    if (task_current_process_id() == 0)
        return QM_ERR_PERMISSION;

    name_address = context->arguments[0];
    elf_address = context->arguments[1];
    elf_size = context->arguments[2];
    if (name_address == 0 || elf_address == 0 ||
        elf_size < 64U || elf_size > QM_SYSCALL_SPAWN_MAX_ELF_SIZE)
        return QM_ERR_RANGE;

    for (i = 0; i < sizeof(process_name); ++i) {
        status = qm_process_runtime_copy_from_user(
            &process_name[i], name_address + i, 1U);
        if (status != QM_OK)
            return status;
        if (process_name[i] == '\0')
            break;
        if ((unsigned char)process_name[i] < 0x21U ||
            (unsigned char)process_name[i] > 0x7EU)
            return QM_ERR_INVALID;
    }
    if (i == 0 || i == sizeof(process_name))
        return QM_ERR_RANGE;

    elf_copy = kmalloc((size_t)elf_size);
    if (elf_copy == NULL)
        return QM_ERR_NO_MEMORY;
    status = qm_process_runtime_copy_from_user(
        elf_copy, elf_address, (size_t)elf_size);
    if (status != QM_OK) {
        (void)kfree(elf_copy);
        return status;
    }

    status = qm_process_runtime_load(process_name, elf_copy,
                                     (size_t)elf_size, &process_id);
    (void)kfree(elf_copy);
    if (status != QM_OK)
        return status;

    status = qm_process_runtime_set_parent(process_id,
                                           task_current_process_id());
    if (status != QM_OK) {
        if (qm_process_runtime_terminate(process_id, -1) == QM_OK)
            (void)qm_process_runtime_reap(process_id);
        return status;
    }

    if (task_spawn_user_process(process_id, &task_id) != 0) {
        (void)qm_process_runtime_cancel_child(process_id);
        if (qm_process_runtime_terminate(process_id, -1) == QM_OK)
            (void)qm_process_runtime_reap(process_id);
        return QM_ERR_NO_SPACE;
    }
    return (qm_syscall_result_t)process_id;
}

static qm_syscall_result_t syscall_wait(
    const qm_syscall_context_t *context)
{
    uint64_t parent_id;
    uint64_t child_id;
    uint64_t user_exit_code;
    uint32_t tick;
    qm_s32_t exit_code = 0;
    qm_status_t status;

    if (context == NULL || context->number != QM_SYSCALL_WAIT)
        return QM_ERR_INVALID;
    parent_id = task_current_process_id();
    child_id = context->arguments[0];
    user_exit_code = context->arguments[1];
    if (parent_id == 0 || child_id == 0 || parent_id == child_id)
        return QM_ERR_PERMISSION;

    for (tick = 0; tick <= QM_SYSCALL_WAIT_MAX_TICKS; ++tick) {
        status = qm_process_runtime_wait(parent_id, child_id, &exit_code);
        if (status == QM_OK) {
            if (user_exit_code != 0) {
                status = qm_process_runtime_copy_to_user(
                    user_exit_code, &exit_code, sizeof(exit_code));
                if (status != QM_OK)
                    return status;
            }
            return (qm_syscall_result_t)child_id;
        }
        if (status != QM_ERR_BUSY)
            return (qm_syscall_result_t)status;
        if (tick == QM_SYSCALL_WAIT_MAX_TICKS)
            return QM_ERR_TIMEOUT;
        if (task_sleep_current(1U) != 0)
            return QM_ERR_STATE;
    }
    return QM_ERR_TIMEOUT;
}

qm_u64_t ring3_syscall_handler(qm_x86_64_trap_frame_t *frame)
{
    qm_syscall_context_t context = {0};
    qm_syscall_result_t result;
    qm_u64_t active_root;

    if (qm_syscall_context_from_x86_64_frame(frame, &context) != QM_OK)
        return (qm_u64_t)QM_ERR_PERMISSION;

    {
        qm_process_runtime_context_reason_t reason = QM_PROCESS_CONTEXT_VALID;
        qm_status_t validation_status =
            qm_process_runtime_validate_user_context_ex(
                context.user_instruction_pointer, context.user_stack_pointer,
                context.flags, &reason);
        if (validation_status != QM_OK) {
            serial_puts("[Ring 3] Invalid syscall return context rejected.\n");
#if defined(QM_SMP_STRESS)
            serial_line_begin();
            serial_puts("[SMP-DIAG] syscall-context status=");
            serial_put_hex32((uint32_t)validation_status);
            serial_puts(" reason=");
            serial_put_hex32((uint32_t)reason);
            serial_puts(" rip=");
            serial_put_hex32((uint32_t)(context.user_instruction_pointer >> 32));
            serial_put_hex32((uint32_t)context.user_instruction_pointer);
            serial_puts(" rsp=");
            serial_put_hex32((uint32_t)(context.user_stack_pointer >> 32));
            serial_put_hex32((uint32_t)context.user_stack_pointer);
            serial_puts(" flags=");
            serial_put_hex32((uint32_t)(context.flags >> 32));
            serial_put_hex32((uint32_t)context.flags);
            serial_puts(" cr3=");
            serial_put_hex32((uint32_t)(vm_current_root_physical() >> 32));
            serial_put_hex32((uint32_t)vm_current_root_physical());
            serial_puts("\n");
            serial_line_end();
#endif
            return (qm_u64_t)validation_status;
        }
    }

    if (context.number == QM_SYSCALL_TEST_EXIT)
        serial_puts("[Ring 3 DEBUG] Exit syscall dispatched.\n");

    active_root = vm_current_root_physical();
    if (context.number == QM_SYSCALL_YIELD ||
        context.number == QM_SYSCALL_SLEEP ||
        context.number == QM_SYSCALL_TEST_EXIT) {
        serial_puts("[Ring 3 DEBUG] syscall number=");
        serial_put_hex32((uint32_t)context.number);
        serial_puts("\n");
    }
    result = qm_syscall_dispatch(&context);
    if (context.number == QM_SYSCALL_YIELD ||
        context.number == QM_SYSCALL_SLEEP) {
        serial_puts("[Ring 3 DEBUG] syscall returned=");
        serial_put_hex32((uint32_t)result);
        serial_puts("\n");
    }
    if (active_root != vm_root_physical() &&
        vm_current_root_physical() == vm_root_physical())
        return QM_X86_64_TRAP_EXIT_TO_KERNEL;
    if (result < 0)
        serial_puts("[Ring 3] System call rejected by dispatcher.\n");
    return (qm_u64_t)result;
}

static int ring3_prepare_processes(void)
{
    static const char *const process_names[RING3_USER_PROCESS_COUNT] = {
        "ring3-worker-a", "ring3-worker-b"
    };
    uint64_t physical = 0;
    uint64_t flags = 0;
    size_t elf_size;
    unsigned int i;
    unsigned int loaded = 0;

    serial_puts("\n[Ring 3] Preparing independent ELF processes for scheduler.\n");
    if (!vm_nx_enabled()) {
        serial_puts("[Ring 3] ERROR: CPU NX support or EFER.NXE unavailable.\n");
        return -1;
    }
    if (!vm_is_active()) {
        if (vm_init() != VM_OK) {
            serial_puts("[Ring 3] ERROR: kernel page-table initialization failed.\n");
            return -1;
        }
        if (vm_activate() != VM_OK) {
            serial_puts("[Ring 3] ERROR: kernel page-table activation failed.\n");
            return -1;
        }
    }
    if (qm_process_runtime_init() != QM_OK) {
        serial_puts("[Ring 3] ERROR: process runtime initialization failed.\n");
        return -1;
    }

    /* Exercise both supervisor copy-fault recovery directions before user tasks start. */
    {
        qm_status_t usercopy_status = qm_usercopy_fault_self_test();
        if (usercopy_status != QM_OK) {
            serial_puts("[Usercopy] Recoverable supervisor page-fault copy fixup: FAIL status=");
            serial_put_hex32((uint32_t)usercopy_status);
            serial_puts("\n");
            return -1;
        }
    }
    serial_puts("[Usercopy] Recoverable supervisor page-fault copy fixup: PASS.\n");

    elf_size = ring3_build_elf_image();
    if (elf_size == 0) {
        serial_puts("[Ring 3] ERROR: ELF smoke image construction failed.\n");
        return -1;
    }

    for (i = 0; i < RING3_USER_PROCESS_COUNT; ++i) {
        qm_process_runtime_info_t *info = &g_ring3_process_info[i];
        if (qm_process_runtime_load(process_names[i], g_ring3_elf_file,
                                    elf_size, &g_ring3_process_ids[i]) != QM_OK) {
            serial_puts("[Ring 3] ERROR: ELF-to-process load failed.\n");
            goto cleanup;
        }
        ++loaded;

        if (qm_process_runtime_query(g_ring3_process_ids[i], info) != QM_OK ||
            info->entry != RING3_CODE_VA || info->owned_page_count != 2U ||
            info->user_stack_pointer == 0 || info->root_physical == 0) {
            serial_puts("[Ring 3] ERROR: process runtime metadata invalid.\n");
            goto cleanup;
        }
        if (qm_process_runtime_query_page(g_ring3_process_ids[i],
                                          RING3_CODE_VA,
                                          &physical, &flags) != QM_OK ||
            !(flags & VM_USER) || (flags & VM_WRITE) ||
            (flags & VM_NO_EXECUTE)) {
            serial_puts("[Ring 3] ERROR: ELF text mapping is not USER/RX.\n");
            goto cleanup;
        }
        if (qm_process_runtime_query_page(g_ring3_process_ids[i],
                info->user_stack_pointer & ~(VM_PAGE_SIZE - 1U),
                &physical, &flags) != QM_OK ||
            !(flags & VM_USER) || !(flags & VM_WRITE) ||
            !(flags & VM_NO_EXECUTE)) {
            serial_puts("[Ring 3] ERROR: process stack mapping is not USER/RW/NX.\n");
            goto cleanup;
        }
        if (qm_process_runtime_query_page(g_ring3_process_ids[i],
                                          0x00200000ULL,
                                          &physical, &flags) != QM_OK ||
            (flags & VM_USER)) {
            serial_puts("[Ring 3] ERROR: shared kernel mapping is user-accessible.\n");
            goto cleanup;
        }
    }

    if (g_ring3_process_info[0].root_physical ==
        g_ring3_process_info[1].root_physical) {
        serial_puts("[Ring 3] ERROR: user processes share a page-table root.\n");
        goto cleanup;
    }

    serial_puts("[Ring 3] ELF loader committed private RX segments.\n");
    serial_puts("[Ring 3] Private PML4 and USER/RW/NX stacks: ready.\n");
    serial_puts("[Ring 3] Kernel identity mappings remain supervisor-only.\n");
    serial_puts("[Ring 3] Two independent process address spaces prepared.\n");
    return 0;

cleanup:
    while (loaded != 0) {
        --loaded;
        if (qm_process_runtime_terminate(g_ring3_process_ids[loaded], -1) != QM_OK ||
            qm_process_runtime_reap(g_ring3_process_ids[loaded]) != QM_OK)
            serial_puts("[Ring 3] WARNING: failed process cleanup; resources retained.\n");
        g_ring3_process_ids[loaded] = 0;
    }
    return -1;
}

static void serial_put_hex32(uint32_t value) {
    static const char digits[] = "0123456789ABCDEF";
    char out[11] = "0x00000000";
    for (int i = 0; i < 8; ++i) {
        out[9 - i] = digits[value & 0xFU];
        value >>= 4;
    }
    out[10] = '\0';
    serial_puts(out);
}

static void serial_dump_multiboot_map(uint32_t magic, uint32_t info_addr) {
    serial_puts("[MM DEBUG] magic=");
    serial_put_hex32(magic);
    serial_puts(" info=");
    serial_put_hex32(info_addr);
    serial_puts("\\n");

    if (!info_addr || (uint64_t)info_addr + 88 > (1ULL << 30)) {
        serial_puts("[MM DEBUG] info address outside mapped range.\\n");
        return;
    }

    const volatile uint32_t *info =
        (const volatile uint32_t *)(uintptr_t)info_addr;

    uint32_t flags = info[0];
    uint32_t mmap_length = info[11];
    uint32_t mmap_addr = info[12];

    serial_puts("[MM DEBUG] flags=");
    serial_put_hex32(flags);
    serial_puts(" mmap_addr=");
    serial_put_hex32(mmap_addr);
    serial_puts(" mmap_length=");
    serial_put_hex32(mmap_length);
    serial_puts("\\n");

    if (!(flags & (1U << 6)) || !mmap_addr || !mmap_length ||
        (uint64_t)mmap_addr + mmap_length > (1ULL << 30)) {
        serial_puts("[MM DEBUG] Multiboot mmap header invalid.\\n");
        return;
    }

    const volatile uint32_t *entry =
        (const volatile uint32_t *)(uintptr_t)mmap_addr;
    uint32_t count = mmap_length / 24;
    if (count > 4) count = 4;

    for (uint32_t i = 0; i < count; ++i) {
        const volatile uint32_t *e =
            (const volatile uint32_t *)(uintptr_t)(mmap_addr + i * 24);

        serial_puts("[MM DEBUG] entry ");
        serial_put_hex32(i);
        serial_puts(" size=");
        serial_put_hex32(e[0]);
        serial_puts(" base_hi=");
        serial_put_hex32(e[2]);
        serial_puts(" base_lo=");
        serial_put_hex32(e[1]);
        serial_puts(" len_hi=");
        serial_put_hex32(e[4]);
        serial_puts(" len_lo=");
        serial_put_hex32(e[3]);
        serial_puts(" type=");
        serial_put_hex32(e[5]);
        serial_puts("\\n");
    }
    (void)entry;
}


/* -------------------------------------------------
 * IDE + MBR + QFS storage initialization
 * Uses the secondary IDE device to avoid modifying
 * the QBoot system disk.
 * ------------------------------------------------- */

static void storage_init(void)
{
    qm_partition_t partitions[4];
    qm_u32_t partition_count = 0;
    qm_u32_t i;
    int result;
    uint32_t pci_device_count = 0U;
    uint32_t legacy_ide_count = 0U;

    serial_puts("\n[Storage] Enumerating PCI devices and binding IDE backend.\n");
    result = qm_pci_ide_discover(&pci_device_count, &legacy_ide_count);
    if (result == QM_OK) {
        serial_puts("[PCI] Devices enumerated: ");
        serial_put_hex32(pci_device_count);
        serial_puts("; legacy IDE controllers bound: ");
        serial_put_hex32(legacy_ide_count);
        serial_puts("\n");
        if (legacy_ide_count == 0U) {
            serial_puts("[Storage] No usable PCI legacy IDE block device found.\n");
            return;
        }
        serial_puts("[Storage] PCI IDE driver registered block devices.\n");
    } else if (result == QM_ERR_NOT_SUPPORTED) {
        serial_puts("[PCI] Hardware enumeration unavailable; attempting legacy IDE fallback.\n");
        result = qm_ide_pio_init();
        if (result != QM_OK) {
            serial_puts("[Storage] Legacy IDE fallback initialization failed.\n");
            return;
        }
    } else {
        serial_puts("[PCI] Hardware enumeration failed; storage initialization stopped.\n");
        return;
    }

    serial_puts("[Storage] IDE block devices ready.\n");

    result = qm_mbr_scan(
        QM_IDE_PRIMARY_SLAVE,
        partitions,
        4,
        &partition_count
    );

    if (result != 0) {
        serial_puts("[Storage] Cannot read secondary disk MBR.\n");
        return;
    }

    if (partition_count == 0) {
        serial_puts("[Storage] No partition found on secondary disk.\n");
        return;
    }

    serial_puts("[Storage] MBR partition table detected.\n");

    for (i = 0; i < partition_count; ++i) {
        /*
         * Normal boot only mounts standard QFS partitions.
         * The dedicated QFS test partition type 0x7F is ignored.
         * Normal boot must never format a disk automatically.
         */
        if (partitions[i].type != 0x83U) {
            serial_puts("[Storage] Skipping non-QFS partition.\n");
            continue;
        }

        result = qfs_mount_at(&partitions[i], "/disk");

        if (result == VFS_OK) {
            serial_puts("[Storage] QFS mounted at /disk.\n");
            return;
        }
    }

    serial_puts("[Storage] No valid QFS partition found.\n");
    serial_puts("[Storage] Disk was NOT formatted or modified.\n");
}

/* QM_PHASE2_PHASE3_BOOT_INIT: ordered startup registry integration. */
static uint32_t g_boot_multiboot_magic;
static uint32_t g_boot_multiboot_info_addr;
static uint32_t g_boot_multiboot_mmap_addr;
static uint32_t g_boot_multiboot_mmap_length;
static qm_boot_info_t g_kernel_boot_info;
static qm_boot_memory_region_t g_kernel_memory_regions[QM_BOOT_MAX_MEMORY_REGIONS];

static qm_lapic_t g_bsp_lapic;

qm_lapic_t *qm_ap_bsp_lapic(void)
{
    return &g_bsp_lapic;
}

static qm_status_t kernel_resched_ipi(void *context, uint32_t cpu_id)
{
    (void)context;
    return qm_ap_send_fixed_ipi(cpu_id, QM_LAPIC_RESCHED_VECTOR);
}

_Static_assert(QM_LAPIC_MMIO_VIRTUAL_BASE == VM_KERNEL_MMIO_BASE,
               "LAPIC and VM kernel MMIO bases must match");

static qm_status_t smp_read_msr(void *context, uint32_t msr,
                                uint64_t *value)
{
    uint32_t low;
    uint32_t high;
    (void)context;
    if (value == NULL)
        return QM_ERR_INVALID;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    *value = ((uint64_t)high << 32) | low;
    return QM_OK;
}

static qm_status_t smp_write_msr(void *context, uint32_t msr,
                                 uint64_t value)
{
    (void)context;
    __asm__ volatile("wrmsr" ::
                     "c"(msr),
                     "a"((uint32_t)value),
                     "d"((uint32_t)(value >> 32)));
    return QM_OK;
}

static qm_status_t smp_map_lapic(void *context, uint64_t physical,
                                 size_t size,
                                 volatile uint32_t **mapping)
{
    uint64_t mapped_physical;
    uint64_t mapped_flags;
    int status;

    (void)context;
    if (physical == 0U || (physical & (VM_PAGE_SIZE - 1U)) != 0U ||
        size != QM_LAPIC_MMIO_SIZE || mapping == NULL)
        return QM_ERR_INVALID;

    status = vm_query_page(VM_KERNEL_MMIO_BASE,
                           &mapped_physical, &mapped_flags);
    if (status == VM_OK) {
        if (mapped_physical != physical ||
            (mapped_flags & (VM_PCD | VM_PWT)) != (VM_PCD | VM_PWT))
            return QM_ERR_BUSY;
    } else {
        if (status != VM_ERR_NOT_MAPPED)
            return QM_ERR_STATE;
        {
            uint64_t flags = VM_WRITE | VM_PCD | VM_PWT;
            if (vm_nx_enabled())
                flags |= VM_NO_EXECUTE;
            status = vm_map_page(VM_KERNEL_MMIO_BASE, physical, flags);
        }
        if (status != VM_OK)
            return QM_ERR_NO_MEMORY;
    }
    if (vm_activate() != VM_OK)
        return QM_ERR_STATE;
    *mapping = (volatile uint32_t *)(uintptr_t)VM_KERNEL_MMIO_BASE;
    return QM_OK;
}

static const void *smp_map_physical(void *context,
                                    uint64_t physical_address,
                                    size_t minimum_size)
{
    (void)context;
    if (physical_address == 0U || physical_address >= 0x40000000ULL ||
        minimum_size == 0U || physical_address > 0x40000000ULL - minimum_size)
        return NULL;
    return (const void *)(uintptr_t)physical_address;
}

static const uint8_t *smp_find_rsdp_bios(void)
{
    const uint8_t *ebda;
    uint32_t ebda_segment;
    uint32_t i;

    ebda_segment = *(const volatile uint16_t *)(uintptr_t)0x40EU;
    if (ebda_segment != 0U) {
        ebda = (const uint8_t *)(uintptr_t)((uint64_t)ebda_segment << 4);
        for (i = 0U; i < 1024U; i += 16U) {
            if (ebda[i] == 'R' && ebda[i + 1] == 'S' &&
                ebda[i + 2] == 'D' && ebda[i + 3] == ' ' &&
                ebda[i + 4] == 'P' && ebda[i + 5] == 'T' &&
                ebda[i + 6] == 'R' && ebda[i + 7] == ' ')
                return ebda + i;
        }
    }
    for (i = 0xE0000U; i < 0x100000U; i += 16U) {
        const uint8_t *rsdp = (const uint8_t *)(uintptr_t)i;
        if (rsdp[0] == 'R' && rsdp[1] == 'S' &&
            rsdp[2] == 'D' && rsdp[3] == ' ' &&
            rsdp[4] == 'P' && rsdp[5] == 'T' &&
            rsdp[6] == 'R' && rsdp[7] == ' ')
            return rsdp;
    }
    return NULL;
}

static void smp_delay_us(void *context, uint32_t microseconds)
{
    uint32_t i;
    (void)context;
    for (i = 0U; i < microseconds * 100U; ++i)
        __asm__ volatile("pause" ::: "memory");
}

static qm_status_t smp_send_ipi(void *context,
                                uint8_t destination_apic_id,
                                uint8_t vector,
                                uint8_t delivery_mode)
{
    qm_status_t status = qm_lapic_send_ipi(
        (qm_lapic_t *)context, destination_apic_id, vector,
        delivery_mode, QM_LAPIC_IPI_TIMEOUT_POLLS);
    if (status != QM_OK) {
        serial_puts("[SMP] LAPIC IPI send failed; mode=");
        serial_put_hex32(delivery_mode);
        serial_puts(" status=");
        serial_put_hex32((uint32_t)status);
        serial_puts("\n");
    }
    return status;
}

static qm_status_t smp_deassert_init(void *context,
                                     uint8_t destination_apic_id)
{
    qm_status_t status = qm_lapic_send_init_deassert(
        (qm_lapic_t *)context, destination_apic_id,
        QM_LAPIC_IPI_TIMEOUT_POLLS);
    if (status != QM_OK) {
        serial_puts("[SMP] LAPIC INIT deassert failed; status=");
        serial_put_hex32((uint32_t)status);
        serial_puts("\n");
    }
    return status;
}

static int smp_is_online(void *context, uint8_t apic_id)
{
    qm_smp_cpu_local_t *cpu;
    (void)context;
    cpu = qm_smp_cpu_local_by_apic_id(apic_id);
    return cpu != NULL &&
           __atomic_load_n(&cpu->registered, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE);
}

#define QM_SMP_AP_TIMER_MIN_TICKS 4U
#define QM_SMP_AP_TIMER_WAIT_POLLS 5000U
#define QM_SMP_IPI_TEST_ROUNDS 2U
#define QM_SMP_IPI_WAIT_POLLS 3000U

static uintptr_t smp_irq_save_disable(void)
{
    uintptr_t flags;
    __asm__ volatile("pushfq; popq %0; cli"
                     : "=r"(flags) :: "memory");
    return flags;
}

static void smp_irq_restore(uintptr_t flags)
{
    if ((flags & (1UL << 9)) != 0U)
        __asm__ volatile("sti" ::: "memory");
    else
        __asm__ volatile("cli" ::: "memory");
}

static int smp_read_ap_timer_counts(uint32_t cpu_id,
                                    uint64_t *ticks,
                                    uint64_t *eoi_count)
{
    qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(cpu_id);
    uint32_t attempt;

    if (cpu == NULL || ticks == NULL || eoi_count == NULL)
        return 0;
    for (attempt = 0U; attempt < 100U; ++attempt) {
        uint64_t eoi_before = __atomic_load_n(
            &cpu->lapic_timer_eoi_count, __ATOMIC_ACQUIRE);
        uint64_t observed_ticks = __atomic_load_n(
            &cpu->timer_ticks, __ATOMIC_ACQUIRE);
        uint64_t eoi_after = __atomic_load_n(
            &cpu->lapic_timer_eoi_count, __ATOMIC_ACQUIRE);

        if (eoi_before == eoi_after && observed_ticks == eoi_after) {
            *ticks = observed_ticks;
            *eoi_count = eoi_after;
            return 1;
        }
    }
    return 0;
}

static qm_status_t smp_wait_for_ap_timer_ticks(uint64_t bsp_ticks_before)
{
    uint32_t poll;
    uint32_t cpu_id;
    int ready = 0;
    uint64_t bsp_ticks_after;

    for (poll = 0U; poll < QM_SMP_AP_TIMER_WAIT_POLLS && !ready; ++poll) {
        ready = 1;
        for (cpu_id = 1U; cpu_id < QM_SMP_MAX_CPUS; ++cpu_id) {
            qm_smp_cpu_local_t *cpu =
                qm_smp_cpu_local_by_index(cpu_id);
            uint64_t ticks;
            uint64_t eoi_count;

            if (cpu == NULL ||
                !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
                continue;
            if (!smp_read_ap_timer_counts(cpu_id, &ticks, &eoi_count) ||
                ticks < QM_SMP_AP_TIMER_MIN_TICKS ||
                eoi_count < QM_SMP_AP_TIMER_MIN_TICKS) {
                ready = 0;
                break;
            }
        }
        if (!ready)
            smp_delay_us(NULL, 1000U);
    }

    if (!ready) {
        serial_puts("[SMP] AP LAPIC timer did not deliver an interrupt.\n");
        return QM_ERR_TIMEOUT;
    }

    for (cpu_id = 1U; cpu_id < QM_SMP_MAX_CPUS; ++cpu_id) {
        qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(cpu_id);
        uint64_t ticks;
        uint64_t eoi_count;

        if (cpu == NULL ||
            !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
            continue;
        if (!smp_read_ap_timer_counts(cpu_id, &ticks, &eoi_count) ||
            ticks < QM_SMP_AP_TIMER_MIN_TICKS ||
            eoi_count < QM_SMP_AP_TIMER_MIN_TICKS)
            return QM_ERR_STATE;
        serial_puts("[SMP] LAPIC timer online logical=");
        serial_put_hex32(cpu_id);
        serial_puts(" ticks=");
        serial_put_hex32((uint32_t)ticks);
        serial_puts(" eoi=");
        serial_put_hex32((uint32_t)eoi_count);
        serial_puts("\n");
    }

    if (qm_smp_cpu_local_get_ticks(0U, &bsp_ticks_after) != QM_OK ||
        bsp_ticks_after != bsp_ticks_before) {
        serial_puts("[SMP] BSP timer ticks changed during AP timer validation.\n");
        return QM_ERR_STATE;
    }
    serial_puts("[SMP] BSP timer ticks unchanged during AP timer validation ticks=");
    serial_put_hex32((uint32_t)bsp_ticks_after);
    serial_puts("\n");
    return QM_OK;
}

static int smp_wait_ipi_count(uint32_t cpu_id, uint64_t minimum_received)
{
    uint32_t poll;

    for (poll = 0U; poll < QM_SMP_IPI_WAIT_POLLS; ++poll) {
        uint64_t received;
        uint64_t eoi_count;

        if (qm_smp_cpu_local_get_ipi_counts(
                cpu_id, &received, &eoi_count) == QM_OK &&
            received >= minimum_received && received == eoi_count)
            return 1;
        smp_delay_us(NULL, 1000U);
    }
    return 0;
}

static qm_status_t smp_bsp_send_test_ipi(uint32_t target_cpu_id)
{
    qm_smp_cpu_local_t *target =
        qm_smp_cpu_local_by_index(target_cpu_id);

    if (target == NULL ||
        !__atomic_load_n(&target->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    if (target->apic_id > UINT8_MAX)
        return QM_ERR_NOT_SUPPORTED;
    return qm_lapic_send_ipi(
        &g_bsp_lapic, (uint8_t)target->apic_id,
        QM_LAPIC_SMP_TEST_VECTOR, QM_LAPIC_IPI_FIXED,
        QM_LAPIC_IPI_TIMEOUT_POLLS);
}

static qm_status_t smp_ap_send_test_ipi(uint32_t source_cpu_id,
                                        uint32_t target_cpu_id)
{
    qm_smp_cpu_local_t *target =
        qm_smp_cpu_local_by_index(target_cpu_id);
    uint64_t source_before;
    uint64_t source_eoi_before;
    uint64_t target_before;
    uint64_t target_eoi_before;
    uint32_t poll;
    qm_status_t send_status;
    qm_status_t ap_send_status = QM_ERR_BUSY;

    if (source_cpu_id == 0U || target == NULL ||
        !__atomic_load_n(&target->online, __ATOMIC_ACQUIRE))
        return QM_ERR_STATE;
    if (target->apic_id > UINT8_MAX)
        return QM_ERR_NOT_SUPPORTED;
    if (qm_smp_cpu_local_get_ipi_counts(
            source_cpu_id, &source_before, &source_eoi_before) != QM_OK ||
        source_before != source_eoi_before ||
        qm_smp_cpu_local_get_ipi_counts(
            target_cpu_id, &target_before, &target_eoi_before) != QM_OK ||
        target_before != target_eoi_before)
        return QM_ERR_STATE;

    send_status = qm_smp_cpu_local_queue_test_ipi(
        source_cpu_id, target->apic_id);
    if (send_status != QM_OK)
        return send_status;
    send_status = smp_bsp_send_test_ipi(source_cpu_id);
    if (send_status != QM_OK)
        return send_status;

    if (!smp_wait_ipi_count(source_cpu_id, source_before + 1U))
        return QM_ERR_TIMEOUT;
    for (poll = 0U; poll < QM_SMP_IPI_WAIT_POLLS; ++poll) {
        qm_status_t status = qm_smp_cpu_local_test_ipi_status(
            source_cpu_id, &ap_send_status);
        if (status == QM_OK)
            break;
        if (status != QM_ERR_BUSY)
            return status;
        smp_delay_us(NULL, 1000U);
    }
    if (poll == QM_SMP_IPI_WAIT_POLLS)
        return QM_ERR_TIMEOUT;
    if (ap_send_status != QM_OK)
        return ap_send_status;
    if (!smp_wait_ipi_count(target_cpu_id, target_before + 1U))
        return QM_ERR_TIMEOUT;
    return QM_OK;
}

static void smp_log_ipi_counts(const char *label, uint32_t cpu_id)
{
    uint64_t received = 0U;
    uint64_t eoi_count = 0U;

    serial_puts(label);
    serial_puts(" logical=");
    serial_put_hex32(cpu_id);
    if (qm_smp_cpu_local_get_ipi_counts(
            cpu_id, &received, &eoi_count) != QM_OK) {
        serial_puts(" counters=ERROR\n");
        return;
    }
    serial_puts(" rx=");
    serial_put_hex32((uint32_t)received);
    serial_puts(" eoi=");
    serial_put_hex32((uint32_t)eoi_count);
    serial_puts("\n");
}

static void smp_log_ipi_route(const char *label, uint32_t source_cpu_id,
                              uint32_t target_cpu_id, uint32_t counter_cpu_id)
{
    uint64_t received = 0U;
    uint64_t eoi_count = 0U;

    serial_puts(label);
    serial_puts(" source=");
    serial_put_hex32(source_cpu_id);
    serial_puts(" target=");
    serial_put_hex32(target_cpu_id);
    if (qm_smp_cpu_local_get_ipi_counts(
            counter_cpu_id, &received, &eoi_count) != QM_OK) {
        serial_puts(" counters=ERROR\n");
        return;
    }
    serial_puts(" rx=");
    serial_put_hex32((uint32_t)received);
    serial_puts(" eoi=");
    serial_put_hex32((uint32_t)eoi_count);
    serial_puts("\n");
}

static qm_status_t smp_run_ipi_communication_test(void)
{
    uintptr_t irq_flags = smp_irq_save_disable();
    uint32_t cpu_id;
    uint32_t first_ap = UINT32_MAX;
    uint32_t second_ap = UINT32_MAX;
    qm_status_t status = QM_OK;

    __asm__ volatile("sti" ::: "memory");

    for (cpu_id = 1U; cpu_id < QM_SMP_MAX_CPUS; ++cpu_id) {
        qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(cpu_id);
        uint32_t round;

        if (cpu == NULL ||
            !__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
            continue;
        if (first_ap == UINT32_MAX)
            first_ap = cpu_id;
        else if (second_ap == UINT32_MAX)
            second_ap = cpu_id;

        for (round = 0U; round < QM_SMP_IPI_TEST_ROUNDS; ++round) {
            uint64_t received;
            uint64_t eoi_count;

            if (qm_smp_cpu_local_get_ipi_counts(
                    cpu_id, &received, &eoi_count) != QM_OK ||
                received != eoi_count) {
                status = QM_ERR_STATE;
                goto done;
            }
            status = smp_bsp_send_test_ipi(cpu_id);
            if (status != QM_OK ||
                !smp_wait_ipi_count(cpu_id, received + 1U)) {
                status = status == QM_OK ? QM_ERR_TIMEOUT : status;
                goto done;
            }
        }
        smp_log_ipi_counts("[SMP] IPI BSP->AP", cpu_id);
    }

    if (first_ap == UINT32_MAX) {
        status = QM_ERR_STATE;
        goto done;
    }
    {
        uint32_t round;
        qm_smp_cpu_local_t *bsp = qm_smp_cpu_local_by_index(0U);
        if (bsp == NULL || bsp->apic_id > UINT8_MAX) {
            status = QM_ERR_NOT_SUPPORTED;
            goto done;
        }
        for (round = 0U; round < QM_SMP_IPI_TEST_ROUNDS; ++round) {
            status = smp_ap_send_test_ipi(first_ap, 0U);
            if (status != QM_OK)
                goto done;
        }
        smp_log_ipi_route("[SMP] IPI AP->BSP", first_ap, 0U, 0U);
    }

    if (second_ap != UINT32_MAX) {
        uint32_t round;
        for (round = 0U; round < QM_SMP_IPI_TEST_ROUNDS; ++round) {
            status = smp_ap_send_test_ipi(first_ap, second_ap);
            if (status != QM_OK)
                goto done;
        }
        smp_log_ipi_route("[SMP] IPI AP->AP", first_ap, second_ap,
                          second_ap);
    }

    for (cpu_id = 0U; cpu_id < QM_SMP_MAX_CPUS; ++cpu_id) {
        qm_smp_cpu_local_t *cpu = qm_smp_cpu_local_by_index(cpu_id);
        if (cpu != NULL &&
            __atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
            smp_log_ipi_counts("[SMP] IPI counters", cpu_id);
    }
done:
    smp_irq_restore(irq_flags);
    return status;
}

static qm_status_t kernel_init_early(void)
{
    serial_puts("Hello, x86_64 kernel!\n");
    if (g_kernel_boot_info.firmware == QM_BOOT_FIRMWARE_BIOS)
        serial_dump_multiboot_map(g_boot_multiboot_magic, g_boot_multiboot_info_addr);
    else
        serial_puts("[BOOT] UEFI boot information is active.\n");
    return QM_OK;
}

static qm_status_t kernel_init_arch(void)
{
    uint64_t active_cr3;
    qm_ap_startup_params_t ap_params;
    qm_status_t ap_status;
    volatile uint8_t *params_page =
        (volatile uint8_t *)(uintptr_t)QM_AP_STARTUP_PARAMS_PHYSICAL_BASE;
    volatile uint8_t *trampoline_page =
        (volatile uint8_t *)(uintptr_t)QM_AP_TRAMPOLINE_PHYSICAL_BASE;
    uintptr_t trampoline_size =
        (uintptr_t)(qm_ap_trampoline_end - qm_ap_trampoline_start);

    if (vm_self_test() != VM_OK) {
        serial_puts("[VM] Paging manager self-test failed before AP startup.\n");
        return QM_ERR_STATE;
    }
    serial_puts("[VM] Paging manager self-test: PASS.\n");

    qm_smp_cpu_local_reset();
    if (qm_x86_64_cpu_boot_stack_top(0U) == 0U ||
        qm_x86_64_cpu_interrupt_stack_top(0U) == 0U)
        return QM_ERR_STATE;
    if (qm_smp_cpu_local_register(0U, qm_smp_apic_id_current(), 1,
                                  qm_x86_64_cpu_boot_stack_top(0U),
                                  qm_x86_64_cpu_interrupt_stack_top(0U)) !=
        QM_OK) {
        serial_puts("[SMP] BSP per-CPU record initialization failed.\n");
        return QM_ERR_STATE;
    }
    serial_puts("[SMP] CPU online logical=0 apic=");
    serial_put_hex32(qm_smp_apic_id_current());
    serial_puts("\n");
    if (qm_x86_64_cpu_descriptor_tables_init(
            0U, qm_x86_64_cpu_interrupt_stack_top(0U)) != QM_OK) {
        serial_puts("[SMP] BSP GDT/TSS initialization failed.\n");
        return QM_ERR_STATE;
    }
    pic_remap();
    idt_init();
    timer_init(100);

    ap_status = qm_ap_startup_layout_validate();
    if (ap_status != QM_OK) {
        serial_puts("[SMP] AP trampoline layout validation failed.\n");
        return ap_status;
    }
    serial_puts("[SMP] BSP per-CPU GDT/TSS and shared IDT initialized.\n");
    {
        qm_acpi_madt_info_t madt_info;
        const uint8_t *rsdp;
        qm_status_t madt_status;
        qm_status_t lapic_status = QM_ERR_STATE;
        const qm_lapic_ops_t lapic_ops = {
            smp_read_msr, smp_write_msr, smp_map_lapic
        };
        const qm_ap_startup_ops_t ap_ops = {
            smp_send_ipi, smp_deassert_init, smp_is_online, smp_delay_us
        };
        uint32_t bsp_apic_id = qm_smp_apic_id_current();
        uint32_t cpu_index;
        uint32_t logical_id = 1U;
        uint32_t started = 0U;
        uint32_t failed = 0U;
        uintptr_t bsp_irq_flags = smp_irq_save_disable();
        uint64_t bsp_tick_baseline;

        if (qm_smp_cpu_local_get_ticks(0U, &bsp_tick_baseline) != QM_OK) {
            smp_irq_restore(bsp_irq_flags);
            return QM_ERR_STATE;
        }

        rsdp = g_kernel_boot_info.acpi_rsdp_physical != 0U ?
            (const uint8_t *)(uintptr_t)g_kernel_boot_info.acpi_rsdp_physical :
            smp_find_rsdp_bios();

        madt_status = rsdp == NULL ? QM_ERR_NOT_FOUND :
            qm_acpi_madt_parse(rsdp, smp_map_physical, NULL,
                               NULL, NULL, &madt_info);
        if (madt_status == QM_OK) {
            serial_puts("[SMP] MADT parsed; CPUs=");
            serial_put_hex32(madt_info.processor_count);
            serial_puts(" LAPIC physical=");
            serial_put_hex32((uint32_t)madt_info.local_apic_physical);
            serial_puts("\n[SMP] Mapping and initializing BSP LAPIC.\n");
            lapic_status = qm_lapic_init(
                &g_bsp_lapic, &lapic_ops, NULL,
                madt_info.local_apic_physical, 0xFFU);
        } else {
            serial_puts("[SMP] ACPI MADT unavailable; status=");
            serial_put_hex32((uint32_t)madt_status);
            serial_puts("\n");
        }

        if (madt_status == QM_OK && lapic_status == QM_OK) {
            serial_puts("[SMP] BSP LAPIC initialized.\n");
            __asm__ volatile("mov %%cr3, %0" : "=r"(active_cr3));
            for (cpu_index = 0U;
                 cpu_index < madt_info.processor_count &&
                 logical_id < QM_SMP_MAX_CPUS;
                 ++cpu_index) {
                qm_acpi_cpu_info_t *cpu = &madt_info.cpus[cpu_index];
                qm_status_t startup_status;
                uint64_t ap_boot_stack_top;
                uint64_t ap_interrupt_stack_top;

                if (!cpu->enabled && !cpu->online_capable)
                    continue;
                if (cpu->is_x2apic)
                    continue;
                if (cpu->apic_id == bsp_apic_id)
                    continue;

                serial_puts("[SMP] Starting AP logical=");
                serial_put_hex32(logical_id);
                serial_puts(" apic=");
                serial_put_hex32(cpu->apic_id);
                serial_puts("\n");
                ap_boot_stack_top =
                    qm_x86_64_cpu_boot_stack_top(logical_id);
                ap_interrupt_stack_top =
                    qm_x86_64_cpu_interrupt_stack_top(logical_id);
                if (ap_boot_stack_top == 0U ||
                    ap_interrupt_stack_top == 0U) {
                    ++failed;
                    ++logical_id;
                    continue;
                }
                startup_status = qm_ap_startup_params_init(
                    &ap_params, logical_id, cpu->apic_id,
                    active_cr3, ap_boot_stack_top,
                    ap_interrupt_stack_top,
                    madt_info.local_apic_physical,
                    (uint64_t)(uintptr_t)&qm_ap_trampoline_entry);
                if (startup_status == QM_OK) {
                    startup_status = qm_ap_startup_install(
                        params_page, trampoline_page, &ap_params,
                        qm_ap_trampoline_start,
                        trampoline_size > UINT32_MAX ? UINT32_MAX :
                                                       (uint32_t)trampoline_size);
                }
                if (startup_status == QM_OK) {
                    serial_puts("[SMP] Trampoline installed; sending INIT/SIPI.\n");
                    startup_status = qm_ap_startup_one(
                        &ap_ops, &g_bsp_lapic, cpu->apic_id,
                        QM_AP_STARTUP_VECTOR,
                        QM_AP_STARTUP_POLL_LIMIT);
                }
                if (startup_status == QM_OK) {
                    ++started;
                    serial_puts("[SMP] CPU online logical=");
                    serial_put_hex32(logical_id);
                    serial_puts(" apic=");
                    serial_put_hex32(cpu->apic_id);
                    serial_puts("\n");
                } else {
                    ++failed;
                }
                ++logical_id;
            }
            if (started != 0U)
                serial_puts("[SMP] AP startup sequence completed for enabled CPUs.\n");
            else
                serial_puts("[SMP] No additional AP reached online state.\n");
        } else {
            if (madt_status == QM_OK) {
                serial_puts("[SMP] BSP LAPIC initialization failed; status=");
                serial_put_hex32((uint32_t)lapic_status);
                serial_puts("\n");
            }
            serial_puts("[SMP] AP startup unavailable; BSP-only mode retained.\n");
        }
        if (qm_smp_cpu_local_online_count() > 1U) {
            qm_status_t validation_status =
                smp_wait_for_ap_timer_ticks(bsp_tick_baseline);
            if (validation_status != QM_OK) {
                smp_irq_restore(bsp_irq_flags);
                return validation_status;
            }
            validation_status = smp_run_ipi_communication_test();
            if (validation_status != QM_OK) {
                serial_puts("[SMP] Fixed-vector IPI communication test failed; status=");
                serial_put_hex32((uint32_t)validation_status);
                serial_puts("\n");
                smp_irq_restore(bsp_irq_flags);
                return validation_status;
            }
        }
        serial_put_hex32(started);
        serial_puts("[SMP] APs online; ");
        serial_put_hex32(failed);
        serial_puts(" startup attempts failed.\n");
        smp_irq_restore(bsp_irq_flags);
    }
    serial_puts("GDT and TSS initialized.\n");
    return QM_OK;
}

static qm_status_t kernel_init_memory(void)
{
    int status;
    status = mm_init_from_boot_info(
        &g_kernel_boot_info,
        g_kernel_boot_info.firmware == QM_BOOT_FIRMWARE_BIOS ?
            g_boot_multiboot_info_addr : 0,
        g_kernel_boot_info.firmware == QM_BOOT_FIRMWARE_BIOS ? 88U : 0,
        g_kernel_boot_info.firmware == QM_BOOT_FIRMWARE_BIOS ?
            g_boot_multiboot_mmap_addr : 0,
        g_kernel_boot_info.firmware == QM_BOOT_FIRMWARE_BIOS ?
            g_boot_multiboot_mmap_length : 0);
    if (status != MM_OK) {
        serial_puts("[MM] ERROR: physical page allocator initialization failed.\n");
        serial_put_hex32((uint32_t)status);
        serial_puts("\n");
        return QM_ERR_IO;
    }
    if (g_kernel_boot_info.firmware == QM_BOOT_FIRMWARE_BIOS)
        serial_puts("Physical page allocator: initialized from Multiboot mmap.\n");
    else
        serial_puts("Physical page allocator: initialized from qm_boot_info_t memory map.\n");
    if (mm_self_test() != MM_OK) {
        serial_puts("Physical page allocator self-test: FAIL.\n");
        return QM_ERR_STATE;
    }
    serial_puts("Physical page allocator self-test: PASS (alloc/free/double-free).\n");

    if (qm_heap_init() != QM_OK) {
        serial_puts("[MM] ERROR: bounded kernel heap initialization failed.\n");
        return QM_ERR_NO_MEMORY;
    }
    serial_puts("[MM] Kernel heap initialized (bounded early arena).\n");

    return QM_OK;
}

static qm_status_t kernel_init_core(void)
{
    qm_status_t status;
    if (fs_init() != 0) {
        serial_puts("[FS] ERROR: filesystem initialization failed.\n");
        return QM_ERR_IO;
    }
    serial_puts("[FS] VFS initialized.\n");
    serial_puts("[FS] RAMFS mounted as root filesystem.\n");

    status = qm_syscall_register(QM_SYSCALL_TEST_EXIT, syscall_test_exit);
    if (status != QM_OK) {
        serial_puts("[SYSCALL] ERROR: test-exit registration failed.\n");
        return status;
    }
    status = qm_syscall_register(QM_SYSCALL_TEST_ECHO, syscall_test_echo);
    if (status != QM_OK) {
        serial_puts("[SYSCALL] ERROR: test-echo registration failed.\n");
        return status;
    }
    status = qm_syscall_register(QM_SYSCALL_WRITE, syscall_write);
    if (status != QM_OK) {
        serial_puts("[SYSCALL] ERROR: bounded write registration failed.\n");
        return status;
    }
    status = qm_syscall_register(QM_SYSCALL_GETPID, syscall_getpid);
    if (status != QM_OK)
        return status;
    status = qm_syscall_register(QM_SYSCALL_YIELD, syscall_yield);
    if (status != QM_OK)
        return status;
    status = qm_syscall_register(QM_SYSCALL_SLEEP, syscall_sleep);
    if (status != QM_OK)
        return status;
    status = qm_syscall_register(QM_SYSCALL_SPAWN, syscall_spawn);
    if (status != QM_OK)
        return status;
    status = qm_syscall_register(QM_SYSCALL_WAIT, syscall_wait);
    if (status != QM_OK)
        return status;
    serial_puts("[SYSCALL] ABI v1: exit, echo, write, getpid, yield, sleep, spawn and wait registered.\n");
    return QM_OK;
}

static qm_status_t kernel_init_storage(void)
{
    if ((g_kernel_boot_info.flags & QM_BOOT_FLAG_RECOVERY) != 0U) {
        serial_puts("[Recovery] Storage initialization skipped in safe mode.\n");
        return QM_OK;
    }
    storage_init();
    return QM_OK; /* Storage is optional when no secondary QFS disk is attached. */
}

/* Shared post-handoff initialization for BIOS and UEFI. */
static void kernel_run_after_boot_info(void)
{
    qm_status_t status;
    qm_kernel_init_entry_t entries[] = {
        {"early-diagnostics", QM_KERNEL_INIT_EARLY, kernel_init_early},
        {"x86-architecture", QM_KERNEL_INIT_ARCH, kernel_init_arch},
        {"physical-memory-and-heap", QM_KERNEL_INIT_MEMORY, kernel_init_memory},
        {"vfs-and-syscall-core", QM_KERNEL_INIT_CORE, kernel_init_core},
        {"storage-filesystem", QM_KERNEL_INIT_FILESYSTEM, kernel_init_storage}
    };
    qm_size_t i;

    for (i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i) {
        status = qm_kernel_init_register(&entries[i]);
        if (status != QM_OK) {
            serial_puts("[KERNEL] ERROR: init callback registration failed.\n");
            serial_put_hex32((uint32_t)status);
            serial_puts("\n");
            for (;;) __asm__ volatile("cli; hlt" ::: "memory");
        }
    }

    status = qm_kernel_init(&g_kernel_boot_info);
    if (status != QM_OK) {
        serial_puts("[KERNEL] ERROR: ordered initialization registry failed.\n");
        serial_put_hex32((uint32_t)status);
        serial_puts("\n");
        for (;;) __asm__ volatile("cli; hlt" ::: "memory");
    }
    serial_puts("[KERNEL] Ordered initialization registry: PASS.\n");

    if ((g_kernel_boot_info.flags & QM_BOOT_FLAG_RECOVERY) != 0U) {
        serial_puts("[Recovery] Safe mode selected; user processes are disabled.\n");
    } else if (ring3_prepare_processes() != 0) {
        serial_puts("[Ring 3] User-process preparation failed; continuing with kernel tasks only.\n");
    }

    task_init();
    task_set_ipi_transport(kernel_resched_ipi, NULL);
    if (g_ring3_process_ids[0] != 0 &&
        task_configure_user_process(TASK_USER_FIRST_ID,
            g_ring3_process_ids[0],
            g_ring3_process_info[0].user_stack_pointer,
            g_ring3_process_info[0].entry) != 0) {
        serial_puts("[Ring 3] ERROR: first user process task configuration failed.\n");
        for (;;) __asm__ volatile("cli; hlt" ::: "memory");
    }
    if (g_ring3_process_ids[1] != 0 &&
        task_configure_user_process(TASK_USER_FIRST_ID + 1U,
            g_ring3_process_ids[1],
            g_ring3_process_info[1].user_stack_pointer,
            g_ring3_process_info[1].entry) != 0) {
        serial_puts("[Ring 3] ERROR: second user process task configuration failed.\n");
        for (;;) __asm__ volatile("cli; hlt" ::: "memory");
    }
    if (g_ring3_process_ids[0] != 0 && g_ring3_process_ids[1] != 0)
        serial_puts("[Ring 3] User process tasks configured: PASS.\n");
    if (task_smp_scheduler_enabled()) {
        if (task_smp_selftest_start(1U) == 0)
            serial_puts("[SMP-SCHED] Self-test task queued per AP; arming AP scheduling.\n");
        else
            serial_puts("[SMP-SCHED] WARNING: self-test task setup failed.\n");
        task_smp_scheduler_arm();
    }
    serial_puts("Starting unified preemptive task scheduler.\n");
    /* New task trampolines enable interrupts only after their context is active. */
    task_start();
}

/* BIOS compatibility entry: the existing Multiboot v1 path is preserved. */
void main(uint32_t multiboot_magic, uint32_t multiboot_info_addr)
{
    uint64_t kernel_base;
    uint64_t kernel_end;
    uint32_t mmap_addr;
    uint32_t mmap_length;
    qm_status_t status;

    serial_init();
    g_boot_multiboot_magic = multiboot_magic;
    g_boot_multiboot_info_addr = multiboot_info_addr;

    if (multiboot_info_addr == 0 ||
        (uint64_t)multiboot_info_addr + 88U > (1ULL << 30)) {
        serial_puts("[BOOT] ERROR: Multiboot info pointer is outside the early identity map.\n");
        for (;;) __asm__ volatile("cli; hlt" ::: "memory");
    }
    mmap_length = ((const volatile uint32_t *)(uintptr_t)multiboot_info_addr)[11];
    mmap_addr = ((const volatile uint32_t *)(uintptr_t)multiboot_info_addr)[12];
    g_boot_multiboot_mmap_addr = mmap_addr;
    g_boot_multiboot_mmap_length = mmap_length;
    kernel_base = (uint64_t)(uintptr_t)&__kernel64_start;
    kernel_end = (uint64_t)(uintptr_t)&__kernel64_end;
    if (kernel_end <= kernel_base || mmap_addr == 0 || mmap_length == 0) {
        serial_puts("[BOOT] ERROR: kernel or Multiboot memory-map range is invalid.\n");
        for (;;) __asm__ volatile("cli; hlt" ::: "memory");
    }

    status = qm_boot_info_from_multiboot_v1(
        multiboot_magic,
        (const void *)(uintptr_t)multiboot_info_addr,
        multiboot_info_addr,
        (const void *)(uintptr_t)mmap_addr,
        mmap_addr,
        g_kernel_memory_regions,
        (uint64_t)(uintptr_t)g_kernel_memory_regions,
        QM_BOOT_MAX_MEMORY_REGIONS,
        kernel_base,
        kernel_end - kernel_base,
        kernel_base,
        (uint64_t)(uintptr_t)&_start64,
        &g_kernel_boot_info);
    if (status != QM_OK) {
        serial_puts("[BOOT] ERROR: Multiboot v1 to qm_boot_info_t conversion failed.\n");
        serial_put_hex32((uint32_t)status);
        serial_puts("\n");
        for (;;) __asm__ volatile("cli; hlt" ::: "memory");
    }
    if ((((const volatile uint32_t *)(uintptr_t)multiboot_info_addr)[0] &
         (1U << 2)) != 0U) {
        uint32_t command_line =
            ((const volatile uint32_t *)(uintptr_t)multiboot_info_addr)[4];
        static const char recovery_command[] = "qboot.recovery=1";
        uint32_t i;
        if (command_line != 0U && command_line < (1U << 30) &&
            sizeof(recovery_command) <= (1U << 30) - command_line) {
            const volatile char *bytes =
                (const volatile char *)(uintptr_t)command_line;
            for (i = 0; i < sizeof(recovery_command); ++i) {
                if (bytes[i] != recovery_command[i])
                    break;
            }
            if (i == sizeof(recovery_command)) {
                g_kernel_boot_info.flags |= QM_BOOT_FLAG_RECOVERY;
                g_kernel_boot_info.command_line_physical = command_line;
            }
        }
    }
    if ((g_kernel_boot_info.flags & QM_BOOT_FLAG_RECOVERY) != 0U)
        serial_puts("[BOOT] QBoot safe recovery entry accepted.\n");
    serial_puts("[BOOT] Versioned qm_boot_info_t constructed and validated.\n");
    kernel_run_after_boot_info();
}

/* UEFI x64 entry: RDI points to a QBoot Protocol v1 structure. */
void main_uefi(qm_boot_info_t *boot_info)
{
    serial_init();
    g_boot_multiboot_magic = 0;
    g_boot_multiboot_info_addr = 0;
    g_boot_multiboot_mmap_addr = 0;
    g_boot_multiboot_mmap_length = 0;

    if (boot_info == NULL || qm_boot_validate_info(boot_info) != QM_OK ||
        boot_info->architecture != QM_BOOT_ARCH_X86_64 ||
        boot_info->firmware != QM_BOOT_FIRMWARE_UEFI) {
        serial_puts("[BOOT] ERROR: invalid UEFI qm_boot_info_t handoff.\n");
        for (;;) __asm__ volatile("cli; hlt" ::: "memory");
    }
    g_kernel_boot_info = *boot_info;
    serial_puts("[BOOT] UEFI qm_boot_info_t accepted.\n");
    kernel_run_after_boot_info();
}
