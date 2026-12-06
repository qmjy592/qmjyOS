# qmjyOS Module Dependency Reference

> Status: compatibility reference
>
> The machine-readable dependency graph is maintained in
> `config/modules.dep`.
> The module selection configuration is maintained in
> `config/modules.conf`.
> QBuild validates these files and generates the build plan.

This document provides architectural guidance only.
It is not an independent source of build dependencies.

## 1. Architectural layers

1. Boot: QBoot and the boot handoff protocol.
2. Architecture: CPU, registers, interrupts and context switching.
3. Kernel Core: initialization, logging, exceptions and core services.
4. Memory: physical memory, paging and memory allocation.
5. Process and Scheduler: processes, threads and scheduling.
6. IPC: inter-process communication.
7. Drivers: device models and hardware drivers.
8. Storage: block devices, partitions and volumes.
9. Filesystem: VFS and filesystem implementations.
10. Network: network devices and protocol stack.
11. Syscall: user/kernel system-call boundary.
12. Runtime: user-space runtime and program loading.
13. Services: system services.
14. Shell and Desktop: command-line and graphical environments.
15. Applications: system applications.
16. Package, Installer and Recovery: system management tools.
17. Development Tools: build, debug and test infrastructure.

## 2. Dependency principles

- Dependencies must point toward lower-level services and stable interfaces.
- Architecture-specific implementation must not leak into generic kernel interfaces.
- Drivers must not depend on applications.
- Filesystems must use storage interfaces rather than specific controller registers.
- User-space applications must use system-call and user-space library interfaces.
- Circular module dependencies are forbidden.
- Optional modules must not silently become mandatory build dependencies.

## 3. Cross-architecture rules

Public interfaces belong in `include/qmjy/`.
Architecture-independent implementation belongs in appropriate common components.
Architecture-specific implementation belongs in:

- `arch/x86_64/`
- `arch/aarch64/`

Do not introduce new AArch64 implementation under the historical `arch/arm64/`
path.

## 4. Build dependency authority

The following files are authoritative:

- `config/modules.conf`: module selection state
- `config/modules.dep`: module dependency graph
- `config/modules.status`: implementation maturity
- `tools/qbuild/module_plan.py`: source-to-object mapping and validation
- `build/modules.mk`: generated build plan; do not edit manually

When this reference conflicts with the machine-readable configuration,
the machine-readable configuration and QBuild validation take precedence.

## 5. Status

This document is retained as an architectural reference.
It does not replace the current module status model in
`docs/architecture/MODULE_STATUS_MODEL.md`.


## Scheduler policy mapping — 2026-12-04

`SCHEDULER_PREEMPTIVE` depends directly on `SCHEDULER` and is built from `sched/policies/round_robin.c`. The policy owns ready-slot selection and quantum-expiry decisions; `sched/core/task.c` retains task lifecycle, state transitions, interrupt-stack and address-space switching. This separation is experimental and does not imply a complete thread subsystem or SMP-safe scheduler.

`SCHEDULER_PREEMPTIVE` 直接依赖 `SCHEDULER`，源码映射为 `sched/policies/round_robin.c`。该策略负责就绪槽轮转选择和时间片到期判断；`sched/core/task.c` 仍负责任务生命周期、状态转换、中断栈和地址空间切换。此拆分仍属实验性实现，不代表完整线程子系统或 SMP 安全调度器。


## Scheduler policy mapping update — 2026-12-04

`SCHEDULER_PREEMPTIVE` is mapped to `sched/policies/round_robin.c` and depends on `SCHEDULER`. This source mapping provides a separately testable ready-slot selection and quantum policy. It does not implement dynamic thread lifecycle, SMP scheduling or establish hardware preemption acceptance; the module remains `experimental`.

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](../audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).
