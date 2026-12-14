# QBoot Handoff Protocol v1

QBoot 是 qmjyOS 自研启动管理器。

本目录定义 QBoot 与内核之间的统一启动信息交接协议。
协议定义不代表所有 BIOS/UEFI/AArch64 启动器均已完成；当前 x86_64 BIOS 与初步 UEFI 实现均仍处于开发/实验阶段，AArch64 尚未实现。

## 1. 基本结构

公共定义：

include/qmjy/boot.h

核心结构：

qm_boot_info_t

启动信息至少包含：

- 协议版本
- 目标架构
- 固件类型
- 内存映射
- 内核物理地址范围
- 内核虚拟入口
- 启动参数
- 已加载模块
- 可选 framebuffer
- ACPI RSDP
- UEFI System Table

## 2. 入口约定

| 平台 | 入口状态 | 启动信息指针 |
|---|---|---|
| x86_64 BIOS | 64 位 Long Mode | RDI |
| x86_64 UEFI | 退出 Boot Services 后 | RDI |
| AArch64 | EL1 | X0 |

具体寄存器状态、分页状态和 CPU 特性必须由协议标志进一步描述。


## 2.1 Current x86_64 BIOS compatibility bridge

The current development bootstrap is still Multiboot v1 based: `boot/bios/boot.S` preserves EAX (magic) and EBX (Multiboot information pointer), and `arch/x86_64/boot/entry64.S` passes them to `main(magic, info_addr)`. The Phase 2 compatibility adapter converts that record and its E820 map into an in-kernel `qm_boot_info_t` before ordered subsystem initialization.

The RDI pointer row above describes the target QBoot handoff ABI, not the current legacy bootstrap register state. A future complete QBoot BIOS implementation must construct the versioned structure itself and enter the kernel with RDI pointing to it; the in-kernel adapter is transitional and currently rejects loaded Multiboot modules.

## 3. 地址约定

结构中的物理地址字段均为物理地址。

内核不得假设未报告的物理内存可用。

内存映射必须满足：

- 地址范围有效
- 不存在重叠
- 长度非零
- 类型明确
- 未知类型默认保留

## 4. 版本兼容

协议主版本改变代表不兼容修改。

新增尾部字段必须增加 struct_size，并提升次版本。

旧内核不得访问 struct_size 范围之外的字段。

v1 保留字段必须为零。

## 5. 生命周期

QBoot 必须保证启动信息及其引用的数据在内核完成复制或明确接管之前保持有效。

## 6. 实现边界

当前 x86_64 BIOS 启动路径仍属于开发用 bootstrap。

BIOS 使用 LBA 17 的校验配置扇区；UEFI 使用 ESP 上的 `EFI/QMJYOS/BOOT.CFG`。两者共享同一 512 字节配置格式，可选择 normal 或 recovery 默认入口，并提供两秒交互选择（R/N）；超时或无输入时使用已配置默认项。UEFI 缺少配置文件时回退到 normal；存在但损坏时拒绝启动。recovery 标志进入内核后会跳过外部存储初始化和 Ring 3 进程启动。

以下功能仍未完成：

- 完整、release-ready QBoot BIOS 启动器
- release-ready UEFI 应用及安全加固（已有初步实现和 OVMF CI 测试）
- ARM64 启动器
- 运行时配置编辑
- 恢复 Shell / 独立恢复用户空间
- 文件系统驱动
- 启动映像签名验证
- Secure Boot 策略


## UEFI implementation handoff details

The x86_64 UEFI loader uses the Microsoft x64 ABI while calling firmware
services. It disables the firmware watchdog before the final memory-map and
ExitBootServices sequence. After a successful ExitBootServices(), it transfers to the kernel
using the System V x86_64 ABI with `RDI = qm_boot_info_t *` and interrupts
disabled. It does not call Boot Services again and does not call
SetVirtualAddressMap; the firmware's pre-virtual-map identity mappings remain
in place until the kernel installs its own page tables.

Protocol v1.1 adds `page_table_root_physical`. UEFI prepares a supervisor-only
1-GiB identity map using 2-MiB pages before ExitBootServices; the kernel entry
switches to that root only after moving to its own low-memory stack. This keeps
the current kernel's first-GiB assumptions aligned with the BIOS bootstrap.

The UEFI memory map is converted from its firmware-specific descriptor stride
to `qm_boot_memory_region_t`. Conventional memory is usable; loader and boot
service allocations remain bootloader-reclaimable; ACPI reclaim/NVS and
unusable memory retain distinct types; unrecognized types are reserved. The
loaded kernel's physical range is marked `QM_MEMORY_KERNEL`.

The legacy BIOS Multiboot v1 bridge remains supported and continues to call
`main(magic, info_addr)`. UEFI uses the alternate ELF entry `_start64_uefi`
and calls `main_uefi(boot_info)`. These paths converge on the same ordered
kernel initialization and scheduler.

> **Current source audit (2026-12-04):** Status, validation evidence and remaining blockers.
