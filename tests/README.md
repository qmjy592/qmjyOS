# Host-side tests / 主机侧测试

The host-side tests exercise selected kernel subsystems without booting QEMU.

主机侧测试用于在不启动 QEMU 的情况下检查部分内核子系统。

## 1. Physical memory allocator / 物理内存分配器

Run from the project root:

    make test-memory

This builds tests/memory_host_test.c with mm/physical/memory.c.

The test checks Multiboot memory-map parsing, overlapping usable ranges,
reservations, allocation, freeing, double-free rejection, reinitialization,
malformed maps and rollback behavior.

该测试检查 Multiboot 内存映射解析、可用区域重叠、保留区间、
页面分配与释放、重复释放拒绝、重新初始化、错误映射和回滚行为。

## 2. Paging manager / 分页管理器

Run:

    make test-paging

This runs the host-side paging manager self-test.

It validates selected inactive page-table data-structure operations.
It does not prove CR3 switching, hardware TLB behavior or complete
address-space isolation.

该测试检查主机侧分页管理器的数据结构操作，但不能证明 CR3 切换、
硬件 TLB 行为或完整地址空间隔离正确。

## 3. Boot image / 启动映像

Run:

    make test-boot

This performs static checks on the generated boot images.

It is not a substitute for an actual BIOS or UEFI boot test
in an emulator or on hardware.

该测试对生成的启动映像执行静态检查，不能替代在模拟器或真实硬件上的
BIOS/UEFI 实际启动测试。

## 4. Public interface header test / 公共接口头文件测试

Run:

    make test-interfaces

This test compiles all public qmjyOS headers together using the host compiler.

It checks basic header compatibility and declaration consistency only.
It does not test the runtime implementation of the declared interfaces.

该测试使用主机编译器一起编译 qmjyOS 公共头文件，
只检查头文件兼容性和声明一致性，不验证接口的运行时实现。

## 5. Limitations / 限制

A host-side test may be unavailable on a host that disallows
the requested low-address memory mappings.

A SKIP result is not a PASS.

如果主机不允许测试所需的低地址内存映射，主机测试可能显示 SKIP。

SKIP 不等于 PASS。

## 6. Test framework status / 测试框架状态

The current Makefile targets include host-side regression tests, boot-image static checks, and QEMU runtime tests for BIOS/UEFI when the required emulator and firmware are available.

The unified QTest runtime framework remains planned.

当前 Makefile 测试目标包括主机侧回归测试、启动映像静态检查，以及在工具/固件齐备时执行 BIOS/UEFI QEMU 运行测试。

统一的 QTest 运行时框架仍处于规划阶段。

See tests/qtest/README.md for the QTest implementation plan.

- `make test-process-runtime`
- `make test-scheduler-aspace`

- `make test-syscall-x86_64-abi` — x86_64 Ring 3 syscall trap-frame argument/return ABI

## Phase 3 runtime test coverage (2026-11-21)

The following host tests are part of QBuild's BIOS test selection:

- `make test-process-runtime`: ELF image to private process address-space runtime and user stack mapping checks.
- `make test-scheduler-aspace`: task/address-space CR3/TSS switching and PIT preemption quantum under the host test harness.
- `make test-syscall-x86_64-abi`: x86_64 syscall trap-frame mapping and argument/result checks.

These tests are host-side. The QEMU BIOS/UEFI scripts additionally require the actual serial markers for private CR3 activation, CPL3 entry, process exit/page reclaim, and the existing scheduler runtime.

Host test executables are generated in `build/tests/host/`, not stored as checked-in binaries. Run `make clean-host-test-artifacts` to remove them before a fresh host test pass.


## Scheduler policy test — 2026-12-04

`make test-scheduler-policy` verifies round-robin ready-slot selection (including wraparound and idle-slot restart) and quantum-expiry behavior. The kernel scheduler uses the same implementation from `sched/policies/round_robin.c`; the policy remains experimental and is not an SMP scheduler.

`make test-scheduler-policy` 验证 Round-Robin 就绪槽选择（包括环绕和空闲槽重启）以及时间片到期判断。内核调度器使用同一份 `sched/policies/round_robin.c` 实现；该策略仍为实验性实现，不是 SMP 调度器。


## User-copy assembly contract test — 2026-12-04

`make test-usercopy-source` checks the x86_64 raw copy fault spans, both fixup stubs, page-fault vector/error-code entry, trap-resume sentinel agreement and self-test ordering. It is a static source-contract test; it does not replace a BIOS/UEFI QEMU runtime run.

`make test-usercopy-source` 检查 x86_64 原始拷贝故障指令范围、两个修复入口、缺页异常向量/错误码入口、trap resume sentinel 一致性和自测试顺序。它是源码静态契约测试，不能替代 BIOS/UEFI QEMU 运行测试。

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](../docs/audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).


## Current regression coverage — 2026-12-07 / 当前回归覆盖

The QBuild default host-test set contains 24 targets. It covers QBuild self-tests; physical memory, paging and heap; VFS, RAMFS and QFS; public interfaces and kernel foundations; ELF64 and process runtime; scheduler address-space and policy; thread lifecycle; block-device lifecycle; user-access fault fixup and syscall ABI; SMP primitives and ACPI MADT parsing; usercopy assembly contracts; PCI fake-backend discovery/binding; QBoot source contracts; and services.

截至 2026-12-07，QBuild 默认主机测试集合包含 24 个目标，覆盖 QBuild 自测试、物理内存/分页/堆、VFS/RAMFS/QFS、公共接口和内核基础、ELF64 与进程运行时、调度器地址空间及策略、线程生命周期、块设备生命周期、用户访问缺页恢复和系统调用 ABI、SMP 原语与 ACPI MADT 解析、usercopy 汇编契约、PCI 假后端枚举/绑定、QBoot 源码契约及服务。

Run the host suite with:

```sh
sh tools/qbuild/qbuild test --arch x86_64 --boot bios --jobs 2
```

This command also selects BIOS boot/runtime tests; it therefore requires QEMU and the configured build tools. For a host-only run, use the target list in `tools/qbuild/qbuild_core.py` with `make`. The complete current validation matrix and evidence boundaries are documented in [Phase 3 Closeout Status](../docs/development/PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).
