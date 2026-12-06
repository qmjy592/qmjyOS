# qmjyOS Architecture Guide / qmjyOS 系统架构详解

## 1. Architectural overview / 架构总览

### 中文

qmjyOS 当前采用“32 位引导层 + 64 位内核层”的两阶段结构。引导层负责满足 Multiboot v1 入口约定、准备最小运行环境、建立初始分页结构并进入 long mode；64 位内核层负责建立 C 运行环境、配置描述符表和中断基础设施、初始化内存管理，并启动 Ring 0 协作式任务。

需要区分三种不同的地址/内存概念：

1. **物理地址（Physical Address）**：内存芯片和物理页框所在的位置。
2. **虚拟地址（Virtual Address）**：CPU 指令访问时使用、由分页硬件翻译的地址。
3. **恒等映射（Identity Mapping）**：某个虚拟地址与同数值的物理地址对应。当前引导页表把前 1 GiB 这样映射。

启动阶段使用的引导页表与分页管理器维护的页表结构不是同一个东西。引导映射在早期启动阶段处于活动状态；Ring 3 运行流程会创建独立地址空间并通过 CR3 激活它。分页管理器自测试则独立检查页表数据结构。

### English

qmjyOS currently uses a two-stage structure: a 32-bit bootstrap layer followed by a 64-bit kernel layer. The bootstrap satisfies the Multiboot v1 entry contract, prepares a minimal execution environment, creates initial paging structures and enters long mode. The 64-bit kernel establishes the C execution environment, configures descriptor tables and interrupt infrastructure, initializes memory management, and starts cooperative Ring 0 tasks.

Three address/memory concepts must be distinguished:

1. **Physical address:** the location of a physical memory byte or frame.
2. **Virtual address:** the address used by CPU instructions and translated by paging hardware.
3. **Identity mapping:** a mapping where a virtual address has the same numeric value as its physical address. The current bootstrap maps the first 1 GiB this way.

The bootstrap page tables and the page-table manager are distinct. The bootstrap mapping is active during early boot. The Ring 3 runtime path creates and activates a separate address space through CR3; the paging manager self-test also checks page-table data structures independently.

## 2. Boot chain: Multiboot to 64-bit kernel / 启动链路：从 Multiboot 到 64 位内核

### 2.1 Multiboot header / Multiboot 头

`boot/bios/boot.S` emits a Multiboot v1 header in the `.multiboot` section. The header contains the magic value `0x1BADB002`, flags `0x2`, and a checksum calculated so that the header fields sum to zero modulo 32 bits. The linker script keeps this section near the beginning of the 32-bit image.

`boot/bios/boot.S` 在 `.multiboot` 段中生成 Multiboot v1 头。头部包含魔数 `0x1BADB002`、标志 `0x2`，以及使头部字段总和按 32 位运算结果为零的校验值。链接脚本通过 `KEEP` 保留该段，并将其放在 32 位映像靠前的位置。

### 2.2 32-bit entry and CPU setup / 32 位入口与 CPU 环境

The `_start` label is assembled in `.code32`. It disables maskable interrupts with `cli` and clears the direction flag with `cld`. It saves the Multiboot registers EAX and EBX into `boot_mb_magic` and `boot_mb_info`, because later setup operations reuse registers.

`_start` 标签以 `.code32` 汇编。入口先用 `cli` 关闭可屏蔽中断，用 `cld` 清除方向标志。随后把 Multiboot 传入的 EAX、EBX 保存到 `boot_mb_magic` 和 `boot_mb_info`，因为后续初始化会复用这些寄存器。

The bootstrap loads a temporary 32-bit GDT with `lgdt`, performs a far jump to selector `0x08` to reload CS, and loads data selectors `0x10` into DS, ES and SS. It then switches ESP to the bootstrap stack reserved in `.bss`.

引导代码通过 `lgdt` 加载临时 32 位 GDT，再远跳转到选择子 `0x08` 以刷新 CS，并把数据选择子 `0x10` 装入 DS、ES 和 SS。随后将 ESP 切换到 `.bss` 中预留的引导栈。

### 2.3 Initial page tables / 初始页表

Three page-aligned 4 KiB structures are reserved in `.bss`: `pml4`, `pdpt`, and `pd`. The bootstrap clears them, links PML4[0] to the PDPT, links PDPT[0] to the page directory, and fills 512 page-directory entries.

引导代码在 `.bss` 中预留三个按 4 KiB 对齐的结构：`pml4`、`pdpt` 和 `pd`。程序清零它们，让 PML4[0] 指向 PDPT、PDPT[0] 指向页目录，然后填充 512 个页目录项。

Each page-directory entry uses flags `0x83`: Present (bit 0), Read/Write (bit 1) and Page Size (bit 7). The physical base advances by `0x200000` (2 MiB) per entry. 512 entries therefore cover 512 × 2 MiB = 1 GiB. The upper paging levels are supervisor-only in this bootstrap mapping; the mapping is broad and not a user/kernel isolation layout.

每个页目录项使用标志 `0x83`：Present（第 0 位）、Read/Write（第 1 位）和 Page Size（第 7 位）。每项物理基址增加 `0x200000`（2 MiB）。512 项总共覆盖 512 × 2 MiB = 1 GiB。引导映射的上层页表项为 supervisor 权限；这是一种范围较大的早期映射，并不是用户/内核隔离布局。

### 2.4 Copying and entering the 64-bit image / 复制并进入 64 位映像

The 64-bit kernel is linked separately at 2 MiB (`linker64.ld`). The 32-bit bootstrap copies the embedded `kernel64.bin` payload to physical address `0x200000`. The outer 32-bit image contains the binary payload through the linker-generated `_binary_kernel64_bin_start` and `_binary_kernel64_bin_end` symbols.

64 位内核通过独立链接脚本 `linker64.ld` 链接到 2 MiB。32 位引导代码把嵌入的 `kernel64.bin` 复制到物理地址 `0x200000`。外层 32 位映像通过链接器生成的 `_binary_kernel64_bin_start` 和 `_binary_kernel64_bin_end` 符号访问这段二进制数据。

The bootstrap loads the physical address of PML4 into CR3, sets CR4.PAE, sets EFER.LME (bit 8) through MSR `0xC0000080`, and sets CR0.PG. It loads the 64-bit GDT and uses a far jump to selector `0x08` and offset `0x200000`. This transfers execution to the 64-bit entry code.

引导代码将 PML4 物理地址写入 CR3，设置 CR4.PAE，通过 MSR `0xC0000080` 设置 EFER.LME（第 8 位），并设置 CR0.PG。随后加载 64 位 GDT，并远跳转到选择子 `0x08`、偏移 `0x200000`，从而进入 64 位入口代码。

**Important:** the current bootstrap explicitly enables long mode and paging, but the inspected code does not show CPU NX capability detection or setting EFER.NXE. Therefore the documentation must not claim that NX page permissions are active merely because `paging.h` defines a `VM_NO_EXECUTE` flag.

**重要：** 当前引导代码明确开启了 long mode 和分页，但检查到的代码没有显示 CPU NX 能力检测，也没有设置 EFER.NXE。因此，不能因为 `paging.h` 定义了 `VM_NO_EXECUTE` 标志，就宣称 NX 页权限已经生效。

## 3. 64-bit entry and C environment / 64 位入口与 C 运行环境

`arch/x86_64/boot/entry64.S` receives the boot magic in EAX and the Multiboot information pointer in EBX. It copies them into R12D and R13D, disables interrupts, clears the direction flag, points RSP at `stack_top64`, aligns the stack to 16 bytes, and clears RBP.

`arch/x86_64/boot/entry64.S` 从 EAX 接收引导魔数，从 EBX 接收 Multiboot 信息指针。它把二者保存到 R12D 和 R13D，关闭中断、清除方向标志，将 RSP 指向 `stack_top64`，按 16 字节对齐栈，并清零 RBP。

It then clears the linker-defined BSS interval `[__bss_start, __bss_end)` using `rep stosb`, restores the boot arguments into the C calling-convention registers EDI and ESI, and calls `main`. If `main` returns, the entry code enters a `cli; hlt` loop.

随后它通过 `rep stosb` 清零链接器定义的 BSS 区间 `[__bss_start, __bss_end)`，把引导参数恢复到 C 调用约定使用的 EDI 和 ESI，然后调用 `main`。如果 `main` 返回，入口代码进入 `cli; hlt` 循环。

The Makefile compiles 64-bit code with `-ffreestanding`, `-nostdlib`, `-mno-red-zone`, `-mno-sse` and `-mno-mmx`. The no-red-zone option is important for a kernel that may receive interrupts on its current stack; the kernel cannot rely on the user-space red-zone convention.

Makefile 使用 `-ffreestanding`、`-nostdlib`、`-mno-red-zone`、`-mno-sse` 和 `-mno-mmx` 编译 64 位代码。对可能在当前栈上接收中断的内核而言，禁用 red zone 很重要；内核不能依赖用户态的 red-zone 约定。

## 4. GDT, selectors and TSS / GDT、选择子与 TSS

### 中文

GDT（Global Descriptor Table）为处理器提供段描述符。即使 64 位模式下大多数地址访问采用平坦模型，代码段属性和特权级仍然重要。当前 `main.c` 构造了以下描述符布局：

| GDT index | Selector | Meaning |
|---:|---:|---|
| 0 | `0x00` | Null descriptor / 空描述符 |
| 1 | `0x08` | Kernel code, DPL 0 / 内核代码段 |
| 2 | `0x10` | Kernel data, DPL 0 / 内核数据段 |
| 3 | `0x18` | User data descriptor, DPL 3 / 用户数据描述符 |
| 4 | `0x20` | User code descriptor, DPL 3 / 用户代码描述符 |
| 5–6 | `0x28` | 64-bit TSS descriptor, occupies 16 bytes / 64 位 TSS 描述符，占 16 字节 |

在用户态栈帧中，RPL 也要设置为 3，因此常见用户数据选择子为 `0x1B`，用户代码选择子为 `0x23`。TSS 选择子为 `0x28`。

TSS（Task State Segment）在 x86_64 中不再承担传统硬件任务切换的主要职责，但仍用于特权级切换时提供内核栈入口。当前代码设置 `tss.rsp0` 指向 `kernel_stack` 顶部，并设置 I/O bitmap base 超出 TSS limit，以表示没有可用 I/O bitmap。

`gdt_load.S` 执行 `lgdt`，再压入内核代码选择子 `0x08` 和重载标签地址，通过 `lretq` 刷新 CS。随后 C 代码执行 `ltr 0x28` 加载 TSS。这个 far return 是刷新 CS 的关键步骤，不应与普通 near `ret` 混淆。

### English

The Global Descriptor Table (GDT) supplies segment descriptors to the processor. Although most 64-bit address accesses use a flat model, code-segment attributes and privilege levels remain important. The current `main.c` constructs the following descriptor layout:

| GDT index | Selector | Meaning |
|---:|---:|---|
| 0 | `0x00` | Null descriptor |
| 1 | `0x08` | Kernel code, DPL 0 |
| 2 | `0x10` | Kernel data, DPL 0 |
| 3 | `0x18` | User data descriptor, DPL 3 |
| 4 | `0x20` | User code descriptor, DPL 3 |
| 5–6 | `0x28` | 64-bit TSS descriptor, occupying 16 bytes |

For a user-mode stack frame, the Requested Privilege Level (RPL) is also set to 3. The resulting user data selector is `0x1B`, and the user code selector is `0x23`. The TSS selector is `0x28`.

In x86_64, the Task State Segment (TSS) no longer primarily performs legacy hardware task switching. It remains important for supplying a kernel stack when a privilege-level transition occurs. The current code sets `tss.rsp0` to the top of `kernel_stack` and places the I/O bitmap base beyond the TSS limit, indicating that no usable I/O bitmap is present.

`gdt_load.S` executes `lgdt`, pushes kernel code selector `0x08` and a reload-label address, and uses `lretq` to refresh CS. C code then executes `ltr 0x28` to load the TSS. This far return is the key CS-reload step and must not be confused with an ordinary near `ret`.

## 5. IDT, exceptions and interrupt frames / IDT、异常与中断栈帧

### 中文

IDT（Interrupt Descriptor Table）包含 256 个门描述符。`idt.c` 负责构造表项并加载 IDTR；异常入口汇编和 IRQ 入口汇编提供 CPU 实际跳转到的代码地址。IDT 表项的代码段选择子必须指向有效的内核代码段，门类型和 DPL 决定哪些事件可以通过软件方式触发。

`excep.S` 为异常向量 0–31 提供入口桩。对于 CPU 自动压入错误码的异常，入口只压入向量号；对于不自动压入错误码的异常，入口先压入一个 0 作为统一占位，再压入向量号。这样公共处理路径就可以按固定顺序读取向量号和错误码。

公共异常入口应保存通用寄存器，保持栈布局稳定，再调用 C 处理函数。当前 `exception.c` 对来自 CPL3 的异常尝试终止当前进程并返回内核；无法隔离的用户异常和内核异常会输出异常名称、错误码、RIP，Page Fault（向量 14）还会读取 CR2，随后进入 `cli; hlt` 停机循环。

需要谨慎对待异常栈帧：CPU 是否额外压入旧 SS:RSP，取决于是否发生特权级切换；某些异常还会有 CPU 错误码。未来若允许 Ring 3，不能假设所有异常帧都只有 RIP、CS、RFLAGS，也不能在没有验证的情况下用固定偏移读取跨特权级字段。

### English

The Interrupt Descriptor Table (IDT) contains 256 gate descriptors. `idt.c` constructs the entries and loads IDTR; the exception and IRQ assembly files provide the code addresses to which the CPU transfers control. An IDT entry's code selector must refer to a valid kernel code segment. Gate type and DPL determine which events may be invoked through software.

`excep.S` provides entry stubs for exception vectors 0–31. For exceptions where the CPU pushes an error code, the stub pushes only the vector number. For exceptions without a CPU error code, the stub first pushes zero as a placeholder and then pushes the vector number. This allows the common path to read the vector and error code in a consistent order.

The common exception entry should save general-purpose registers, maintain a stable stack layout, and call the C handler. Exceptions originating in CPL3 attempt to terminate the active process and resume the kernel; uncontained user faults and kernel faults print the exception name, error code and RIP. Page Fault (vector 14) also reports CR2 before the terminal `cli; hlt` loop.

Exception frames require care: whether the CPU also pushes old SS:RSP depends on whether a privilege transition occurred; some exceptions also carry a CPU-pushed error code. The current CPL3 runtime uses a defined trap frame for its syscall entry; other exception frame shapes still require vector/error-code-aware handling. Do not assume every frame has the same fields.

## 6. PIC, PIT and IRQ flow / PIC、PIT 与 IRQ 流程

The current code remaps the legacy 8259 PIC so that master IRQs begin at vector 32 (`0x20`) and slave IRQs begin at vector 40 (`0x28`). It masks all slave IRQs and unmasks master IRQ0 and IRQ1. IRQ0 is the PIT timer; IRQ1 is the keyboard controller.

当前代码把传统 8259 PIC 重映射，使主片 IRQ 从向量 32（`0x20`）开始，从片 IRQ 从向量 40（`0x28`）开始。代码屏蔽所有从片 IRQ，只开放主片 IRQ0 和 IRQ1。IRQ0 对应 PIT 定时器，IRQ1 对应键盘控制器。

`timer.c` programs PIT channel 0 using the input clock of approximately 1,193,182 Hz. The divisor is derived from the requested frequency and clamped to the 16-bit counter range. The interrupt path increments a 64-bit tick counter.

`timer.c` 使用约 1,193,182 Hz 的输入时钟配置 PIT 通道 0。分频值由请求频率计算，并限制在 16 位计数器范围内。定时器中断路径会增加一个 64 位 tick 计数器。

`irq_entry.S` pushes a synthetic error-code slot and the remapped vector, saves general-purpose registers, aligns the stack before calling C, restores the original stack and registers, removes the two synthetic stack slots, and executes `iretq`. `irq.c` dispatches vector 32 to `timer_tick` and sends EOI; vector 33 currently sends EOI without reading keyboard data.

`irq_entry.S` 压入模拟错误码槽和重映射后的向量号，保存通用寄存器，在调用 C 函数前对齐栈，随后恢复原栈和寄存器，移除两个模拟栈槽并执行 `iretq`。`irq.c` 将向量 32 分发到 `timer_tick` 并发送 EOI；向量 33 当前只发送 EOI，并不读取键盘数据。

## 7. Physical memory allocator / 物理内存分配器

### 中文

`memory.c` 解析 Multiboot v1 信息结构中的内存映射字段。它检查 Multiboot magic、info flags、mmap 地址与长度，并按每条记录的 size 字段遍历变长条目。只有 type 1（可用内存）范围会进入候选管理区间。

分配器以 4 KiB 页为单位管理物理内存，使用位图记录页是否被占用。当前实现把管理上限限制为 1 GiB，因为引导阶段只建立了前 1 GiB 的恒等映射；这使早期分配器不会返回当前内核无法直接访问的高地址页框。

分配器会保留低端内存、内核映像以及 Multiboot 结构和调用方显式保留的区间。它区分“可管理页数”和“当前空闲页数”，并拒绝非法释放、重复释放，以及会覆盖仍在使用分配页的保留请求。初始化失败时会将分配器置为不可用状态，避免继续使用半初始化的数据。

### English

`memory.c` parses the memory-map fields in the Multiboot v1 information structure. It validates the Multiboot magic, information flags, map address and length, then walks variable-sized entries using each record's size field. Only type-1 (available RAM) ranges are considered candidates for management.

The allocator manages physical memory in 4 KiB pages and uses a bitmap to track page occupancy. Its current upper limit is 1 GiB because the bootstrap only creates an identity map for the first 1 GiB. This conservative limit prevents the early allocator from returning high physical frames that the current kernel cannot directly access through its bootstrap mapping.

The allocator reserves low memory, the kernel image, Multiboot structures and caller-specified ranges. It distinguishes the number of managed pages from the number of currently free pages. It rejects invalid frees, double frees, and reservation requests that would overlap a live allocation. If initialization fails, the allocator becomes unavailable rather than exposing partially initialized state.

## 8. Virtual memory manager / 虚拟内存管理器

### 中文

`paging.c` 管理一组静态的 4 KiB 页表页池。每张表有 512 个 64 位表项，对应 x86_64 四级分页中的一个层级。虚拟地址索引依次从 bit 39、30、21 和 12 取 9 位，分别索引 PML4、PDPT、PD 和 PT。

`vm_map_page` 检查地址规范性、4 KiB 对齐、物理地址范围和叶子标志，然后逐级查找或创建页表。创建过程中记录新表和权限提升记录；失败时回滚，以免留下部分建立的页表链。用户映射要求祖先页表项也具有 U/S 用户位，否则即使叶子 PTE 设置 U/S，CPU 仍会拒绝用户访问。

`vm_unmap_page` 清除叶子 PTE，并从下向上回收空页表页，但保留根表。`vm_query_page` 返回物理地址与叶子标志。`vm_self_test` 对未激活页表池执行映射、查询、重复映射、解除映射和用户权限路径等测试。

模块层限制：`vm_init` 本身创建内核页表根，不在调用时加载 CR3；页表页来自静态池，不由物理页分配器分配。Phase 3 进程运行时另外创建用户地址空间并激活私有 CR3，因而已有有限活动地址空间路径，但尚非完整 VM 子系统。

### English

`paging.c` manages a static pool of 4 KiB page-table pages. Each table contains 512 64-bit entries, corresponding to one level of x86_64 four-level paging. The virtual-address indices are extracted as nine-bit fields at bit positions 39, 30, 21 and 12, selecting PML4, PDPT, PD and PT respectively.

`vm_map_page` validates canonical-address range, 4 KiB alignment, physical-address range and leaf flags, then walks or creates page-table levels. During creation it records newly allocated tables and ancestor-permission promotions; on failure it rolls these changes back so that a partially created hierarchy is not left behind. A user mapping requires the U/S user bit in every ancestor entry; setting U/S only in the leaf PTE is insufficient for user access.

`vm_unmap_page` clears the leaf PTE and reclaims empty page-table pages from the bottom upward while preserving the root. `vm_query_page` returns the physical address and leaf flags. `vm_self_test` exercises mapping, querying, duplicate mapping, unmapping and the user-permission path within the inactive page-table pool.

Module-level limitation: `vm_init` creates the kernel page-table root but does not itself load CR3; page-table pages still come from a static pool, not the physical allocator. The Phase 3 process runtime separately creates and activates a private user CR3, so an active address-space path exists, but this is not a complete virtual-memory subsystem.

## 9. Ring 0 cooperative scheduler / Ring 0 协作式调度器

### 中文

`task.c` 定义两个演示任务 `task_a` 和 `task_b`。每个任务拥有独立栈和一个 `struct context`。初始化时，代码在任务栈上构造与 `switch.S` 弹栈顺序匹配的初始上下文，其中保存 R15、R14、R13、R12、RBX、RBP 和返回地址。

`switch.S` 的 `switch_to(old_ctx, new_ctx)` 先把当前任务的被调用者保存寄存器压栈，将当前 RSP 写入旧任务上下文指针，再把 RSP 切换到新任务上下文，恢复寄存器并 `ret` 到新任务上次停留的位置。新任务第一次启动时会进入 `task_trampoline`，由 R12 取出任务函数入口并调用。

`task_yield` 计算下一个任务、更新当前任务指针和切换计数，再调用 `switch_to`。这属于协作式调度：任务必须主动调用 `task_yield` 才会让出 CPU。如果任务永远不让出 CPU，其他任务不会因为 PIT tick 自动运行。

### English

`task.c` defines two demonstration tasks, `task_a` and `task_b`. Each task owns a separate stack and a `struct context`. During initialization, the code constructs an initial stack frame matching the pop order in `switch.S`, containing R15, R14, R13, R12, RBX, RBP and a return address.

`switch.S` implements `switch_to(old_ctx, new_ctx)`. It pushes the current task's callee-saved registers, stores the current RSP through the old-context pointer, switches RSP to the new context, restores the registers and returns to the point where the new task previously stopped. On first launch, a new task enters `task_trampoline`, which takes the task function address from R12 and calls it.

`task_yield` selects the next task, updates the current-task pointer and switch count, then calls `switch_to`. This is cooperative scheduling: a task must explicitly call `task_yield` to yield the CPU. If a task never yields, another task will not run merely because PIT ticks occur.

## 10. Main initialization order / 主流程初始化顺序

The current `main` sequence is important because it describes the actual integration:

当前 `main` 的顺序很重要，因为它体现了实际集成关系：

1. Initialize serial output and print the kernel banner.
   初始化串口并输出内核启动信息。
2. Initialize the physical allocator from Multiboot information and run its self-test if initialization succeeds.
   根据 Multiboot 信息初始化物理分配器；成功后运行自测试。
3. Run the paging manager self-test. The test operates on inactive page tables.
   运行分页管理器自测试；该测试操作的是未激活页表。
4. Remap the PIC, initialize the IDT and program the PIT.
   重映射 PIC、初始化 IDT 并配置 PIT。
5. Initialize GDT and TSS.
   初始化 GDT 和 TSS。
6. Initialize filesystem and register the test syscall handlers.
   初始化文件系统并注册测试系统调用处理程序。
7. Prepare the ELF process runtime, private page-table root and USER/RW/NX user stack; activate CR3 and enter CPL3.
   准备 ELF 进程运行时、私有页表根及 USER/RW/NX 用户栈，激活 CR3 并进入 CPL3。
8. The Ring 3 probe exercises syscall echo/return and exit; the runtime reclaims its pages, then starts the two-task cooperative Ring 0 scheduler.
   Ring 3 测试执行系统调用 echo/返回与退出；运行时回收进程页后，启动双任务 Ring 0 协作式调度。

## 11. Security and correctness boundaries / 安全与正确性边界

- **Limited user isolation exists:** the Phase 3 runtime uses a private page-table root and validates user stack/page permissions. This is not proof of complete isolation across all address-space, TLB, or concurrent mapping edge cases.
  **已有有限用户隔离路径：** Phase 3 运行时使用独立页表根并检查用户栈/页面权限；这不代表所有地址空间、TLB 或并发映射边界均已验证。

- **NX is enabled conditionally:** the BIOS bootstrap checks CPU NX support and enables EFER.NXE when supported. NX behavior still requires runtime fault tests on the target CPU/emulator.
  **NX 条件启用：** BIOS 引导检测 CPU NX 支持，并在支持时启用 EFER.NXE；NX 故障行为仍需目标 CPU/模拟器运行测试。

- **CR3 switching is integrated in the Phase 3 path:** the runtime activates a private CR3; scheduler/address-space switching is covered by host tests but is not a complete concurrent process scheduler.
  **CR3 切换已接入 Phase 3 路径：** 运行时激活独立 CR3；调度器/地址空间切换有主机测试，但尚不是完整并发进程调度。

- **No preemption:** the timer path does not switch task contexts.
  **没有抢占：** 定时器路径不会切换任务上下文。

- **Kernel faults are terminal; selected CPL3 faults are contained:** the exception handler attempts to terminate the current process on user-origin exceptions, but this is not comprehensive fault recovery.
  **内核异常仍是终止性的；部分 CPL3 异常可被隔离：** 异常处理器尝试终止用户进程，但这不是全面故障恢复。

- **No complete syscall ABI:** a user-to-kernel service interface must be designed, validated and documented before Ring 3 can be considered useful.
  **没有完整系统调用 ABI：** 在 Ring 3 可被视为可用之前，必须设计、验证并记录用户到内核的服务接口。

## 12. Architecture glossary / 架构术语表

| Term | Meaning / 含义 |
|---|---|
| Multiboot v1 | Bootloader-to-kernel loading contract / 引导器与内核之间的加载约定 |
| GDT | Global Descriptor Table / 全局描述符表 |
| IDT | Interrupt Descriptor Table / 中断描述符表 |
| TSS | Task State Segment; supplies privilege-transition stack pointers in x86_64 / 任务状态段；在 x86_64 中提供特权级切换栈指针 |
| PIC | Programmable Interrupt Controller / 可编程中断控制器 |
| PIT | Programmable Interval Timer / 可编程间隔定时器 |
| IRQ | Hardware interrupt request / 硬件中断请求 |
| EOI | End Of Interrupt acknowledgement / 中断结束确认 |
| CR3 | Register containing the active top-level paging structure address / 保存活动顶层页表地址的寄存器 |
| PML4 | Top-level table in four-level x86_64 paging / x86_64 四级分页的顶层表 |
| PTE | Page-table entry / 页表项 |
| U/S | User/Supervisor permission bit / 用户态与内核态权限位 |
| NX | No-Execute page permission, subject to CPU support and EFER.NXE / 禁止执行页权限，依赖 CPU 支持和 EFER.NXE |
| Ring 0 | Most privileged x86 execution level / x86 最高特权级 |
| Ring 3 | Least privileged x86 execution level / x86 最低特权级 |
| Cooperative scheduling | Tasks yield explicitly / 任务主动让出 CPU 的调度方式 |
| Preemptive scheduling | Kernel can interrupt a running task and switch it / 内核可中断运行任务并切换的调度方式 |

<!-- QMjyOS-DOCS-CI-14 -->

## Architecture Status and Implementation Boundaries

### 中文

当前架构状态应区分基础实现、实验性实现和计划实现。

**已经具备基础实现或测试证据的部分：**

- x86_64 BIOS 构建与启动路径。
- GDT/TSS/IDT 基础。
- 内存管理和分页基础。
- VFS/RAMFS 基础。
- Ring 3 基础特权级转换。
- Ring 0 协作式调度。
- QBuild v1.0.0。
- 主机端 ASan/UBSan 测试。

**仍需继续完成或验收的部分：**

- 完整的用户空间地址隔离。
- 完整的进程与线程管理。
- 抢占式任务调度。
- 稳定的系统调用 ABI。
- 完整的 QBoot 启动管理器。
- 完整、release-ready 的 x86_64 UEFI 启动与安全加固（已有初步实现和 CI 测试）。
- AArch64 平台支持。
- 完整桌面环境及基础应用。
- 安装器和恢复环境。
- 全流程中英文语言切换。

### 调度和进程模型

当前双任务测试证明协作式任务可以交替执行，
不能据此宣称抢占式调度已完成。

进程 metadata registry 仍只是元数据层；Phase 3 runtime 已接入独立 CR3、用户栈、CPL3 测试及退出回收，但尚未完成多进程并发调度和完整生命周期管理。

### 用户态模型

Phase 3 QEMU 运行标志报告用户进程通过私有 CR3 进入 CPL3、执行测试 syscall 并退出；这仍是有限测试运行时，不是完整用户态环境。
完整用户空间隔离、系统调用 ABI 和进程级资源保护
仍需要独立实现和测试。

### 启动模型

当前 x86_64 BIOS 启动路径是开发 bootstrap。
正式产品需要完成自研 QBoot，并独立验收 BIOS/UEFI
启动链路。不能将现有 bootstrap 描述为完整 QBoot。

### 桌面与应用模型

QDesktop、QWindow、QGraphics、QTheme、QIcon、
QDock、QStatus、QStart，以及文件管理器、设置、
终端和基础系统应用，在没有实际实现和测试之前
均应标记为计划或开发中。

### English

Architecture documentation distinguishes foundational,
experimental, and planned implementations.

Implemented foundations include the x86_64 BIOS build path,
GDT/TSS/IDT, memory-management foundations, VFS/RAMFS,
a basic Ring 3 transition test, cooperative Ring 0 scheduling,
QBuild v1.0.0, host ASan/UBSan testing, and an initial private-CR3 Ring 3 process runtime.

Outstanding work includes full user-space isolation,
complete process/thread management, preemptive scheduling,
a stable syscall ABI, a complete self-developed QBoot,
release-ready UEFI hardening and AArch64 support, the desktop environment,
basic applications, installer, recovery, and end-to-end
Chinese/English localization.

A cooperative scheduler test is not evidence of preemptive
scheduling. A process metadata registry is not a complete
process/address-space implementation. The current Phase 3 runtime test
is not proof of complete isolation or production process support.

The BIOS bootstrap and the initial UEFI path must not be described as
release-ready QBoot products.

Desktop components and applications remain planned until
their implementation and acceptance tests are available.


## Current Architecture Status — 2026-11-21

### 中文：当前实现边界

当前已有实验性 ELF64 进程运行时、私有页表根、用户栈权限检查、CR3 激活和 CPL3 入口，并具备测试 syscall 路径及运行时页回收。

这不代表已经具备完整用户空间或安全沙箱。fault-safe user-copy、全面用户异常恢复、多独立用户进程并发调度、每任务内核栈、完整线程生命周期、抢占式调度、SMP 和生产级 syscall ABI 仍未完成。

BIOS bootstrap 不等于完整 QBoot BIOS 管理器。UEFI 仍需兼容性与安全加固。持久化存储、完整驱动生态、桌面、安装器、恢复环境和全面安全审计仍是后续工作。

### English: Current implementation boundaries

The experimental ELF64 process runtime has a private page-table root, user-stack permission checks, CR3 activation, CPL3 entry, test syscall paths, and runtime-page reclamation.

This is not a complete userspace or secure sandbox. Fault-safe user copies, comprehensive user-fault recovery, concurrent independent processes, per-task kernel stacks, full thread lifecycle, preemption, SMP, and a production syscall ABI remain incomplete.

The BIOS bootstrap is not a complete QBoot BIOS manager. UEFI hardening, persistent storage, the complete driver ecosystem, desktop, installer, recovery environment, and full security audit remain outstanding.

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](docs/audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).


## Runtime status update — 2026-12-07 / 运行时状态更新

Earlier sections that describe only cooperative scheduling or a pre-preemption Ring 3 path are historical descriptions of earlier snapshots. The current x86_64 single-core runtime has a fixed-task PIT-preemptive scheduler. Each task has a normal execution stack and a dedicated TSS.RSP0 interrupt stack; the scheduler updates the active task's interrupt-stack top and Ring 3 continuation. The 2026-12-07 developer-reported BIOS and UEFI QEMU runs passed the CPL3-origin PIT-preemption marker and observed both kernel demonstration tasks running.

前文仅描述协作式调度或尚未加入抢占的 Ring 3 路径，均属于较早源码快照的历史记录。当前 x86_64 单核运行时已具备固定任务 PIT 抢占式调度。每个任务拥有普通执行栈和独立 TSS.RSP0 中断栈；调度器会更新当前任务的中断栈顶及 Ring 3 续执行入口。开发者报告的 2026-12-07 BIOS 与 UEFI QEMU 运行均通过 CPL3 来源 PIT 抢占标记，并观察到两个内核演示任务运行。

This is still a fixed-slot single-core scheduler, not an SMP scheduler. The ACPI MADT parser discovers processor topology but does not start APs. Per-CPU scheduling, INIT/SIPI startup, Local APIC/IOAPIC routing, cross-core synchronization and stress tests remain unimplemented or unaccepted. See [Phase 3 Closeout Status](docs/development/PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).

这仍是固定任务槽的单核调度器，不是 SMP 调度器。ACPI MADT 解析器只发现处理器拓扑，不负责启动 AP。每 CPU 调度、INIT/SIPI 启动、Local APIC/IOAPIC 路由、跨核同步和压力测试仍未实现或验收。详见[第三阶段收尾状态](docs/development/PHASE3_CLOSEOUT_2026-12-07_CN_EN.md)。
