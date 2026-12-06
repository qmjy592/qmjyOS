# Build, Run and Testing Guide / 构建、运行与测试说明

## 1. Toolchain / 工具链

The current Makefile expects:

当前 Makefile 预期需要：

- `clang`: compiles freestanding 32-bit and 64-bit objects.
  `clang`：编译 freestanding 32 位和 64 位目标文件。
- `ld.lld`: links the 32-bit bootstrap image and the 64-bit kernel image.
  `ld.lld`：链接 32 位引导映像和 64 位内核映像。
- `llvm-objcopy`: converts the 64-bit ELF into a flat binary and embeds it as a binary object.
  `llvm-objcopy`：把 64 位 ELF 转换为平坦二进制，并将其嵌入为二进制目标文件。
- `make`: runs the build rules.
  `make`：执行构建规则。
- `qemu-system-x86_64`: runs the image for emulation, if available.
  `qemu-system-x86_64`：在可用时运行模拟器测试。

Tool package names differ between Linux distributions and Termux. Verify the actual executable names with `command -v`.

不同 Linux 发行版和 Termux 的软件包名称可能不同。请用 `command -v` 确认实际可执行文件名称。

## 2. Build / 构建

From the repository root:

在仓库根目录执行：

```sh
sh tools/qbuild/qbuild build --arch x86_64 --boot bios --jobs 2
```

The build has two linked stages. `kernel64.elf` is linked with `linker64.ld` at 2 MiB. `kernel64.bin` is extracted from that ELF. The binary is converted into `kernel64.o`, which is embedded into the 32-bit outer image. `kernel.elf` is then linked with `linker32.ld`, keeping the Multiboot header near the start of the image.

构建分为两个链接阶段。`kernel64.elf` 使用 `linker64.ld` 链接到 2 MiB；随后提取为 `kernel64.bin`。该二进制被转换为 `kernel64.o` 并嵌入 32 位外层映像。最后使用 `linker32.ld` 链接生成 `kernel.elf`，并把 Multiboot 头保留在映像靠前位置。

A successful `make` proves that the configured compiler and linker accepted the source and produced the target. It does not prove that the bootloader recognizes the image, that long-mode entry is correct, that interrupts return safely, or that memory isolation is secure.

`make` 成功只能证明当前编译器和链接器接受了源码并生成目标文件。它不能证明引导器能够识别映像、长模式入口正确、中断能够安全返回，或内存隔离具备安全性。

## 3. QEMU run / QEMU 运行

If QEMU is installed and supports the selected image format:

如果已安装 QEMU 且支持当前映像格式：

```sh
make run
```

The Makefile currently invokes:

Makefile 当前执行的命令为：

```sh
qemu-system-x86_64 -kernel kernel.elf -nographic -no-reboot
```

Capture the full serial output. Check whether the kernel banner, memory allocator messages, paging self-test result, GDT/TSS message, Phase 3 private-CR3/CPL3/process-exit markers, scheduler startup message and task output appear. Do not infer success from QEMU merely opening or from a linker exit code.

请保存完整串口输出。检查是否出现内核启动标志、内存分配器信息、分页自测试结果、GDT/TSS 信息、Phase 3 独立 CR3/CPL3/进程退出标志、调度器启动信息和任务输出。不能仅凭 QEMU 窗口打开或链接器退出码推断系统运行成功。

## 4. Host-side memory allocator test / 主机侧内存分配器测试

Run:

执行：

```sh
make test-memory
```

This builds `tests/memory_host_test.c` with `mm/physical/memory.c` as a normal host process. The test maps fake Multiboot information and memory-map buffers at low virtual addresses, then checks parsing, range overlap accounting, reservations, allocation, freeing, double-free rejection, reinitialization and malformed-map handling.

该测试将 `tests/memory_host_test.c` 与 `mm/physical/memory.c` 编译为普通主机进程。测试会在低虚拟地址映射伪造的 Multiboot 信息和内存映射缓冲区，然后检查解析、区间重叠计数、保留区间、分配、释放、重复释放拒绝、重新初始化和错误映射处理。

The test may return exit code 77 with a SKIP message if the host disallows the requested low-address mappings. SKIP is not the same as PASS; it means the environment prevented the test from running.

如果主机不允许所请求的低地址映射，测试可能返回退出码 77 并显示 SKIP。SKIP 不等于 PASS，它表示环境限制导致测试没有运行。

Optional UndefinedBehaviorSanitizer test:

可选的 UndefinedBehaviorSanitizer 测试：

```sh
mkdir -p build/test-evidence
gcc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined \
  -fno-sanitize-recover=all -I. mm/physical/memory.c tests/memory_host_test.c \
  -o build/test-evidence/qmjyOS-memory-test-ubsan
build/test-evidence/qmjyOS-memory-test-ubsan
```

## 5. What each test proves / 各测试能证明什么

| Test / 测试 | Evidence / 证据 | Does not prove / 不能证明 |
|---|---|---|
| `make` | Compilation and linking / 编译与链接 | Runtime correctness / 运行正确性 |
| QEMU boot | Boot path reaches observed output / 启动路径到达实际观察到的输出 | Complete hardware compatibility or security / 完整硬件兼容性或安全性 |
| Physical allocator host test | Allocator parsing/accounting behavior under harness / 测试框架下分配器解析和计数行为 | Real boot memory-map correctness on every machine / 所有真实机器上的引导内存映射正确性 |
| `vm_self_test` and Ring 3 test | Page-table data-structure checks plus the observed CR3 activation and basic CPL3/syscall round trip / 页表数据结构检查，以及实际观察到的 CR3 激活、CPL3 和系统调用往返 | Complete process isolation, all TLB edge cases or security / 完整进程隔离、所有 TLB 边界情况或安全性 |
| Fixed-task PIT-preemptive scheduler | BIOS/UEFI QEMU logs report CPL3-origin PIT preemption and progress by task A/B / BIOS/UEFI QEMU 日志报告来自 CPL3 的 PIT 抢占及任务 A/B 推进 | Dynamic unbounded scheduling, SMP or cross-core synchronization / 动态无界调度、SMP 或跨核同步 |
| GDT/TSS and Ring 3 runtime output | GDT/TSS setup, private CR3, USER/RW/NX stack, checked syscall and dedicated RSP0 stack preemption / GDT/TSS 初始化、独立 CR3、USER/RW/NX 栈、经校验系统调用及独立 RSP0 栈抢占 | Complete userspace ABI, full isolation or security audit / 完整用户态 ABI、完整隔离或安全审计 |

## 6. Recommended test sequence / 推荐测试顺序

1. Build BIOS with QBuild: `sh tools/qbuild/qbuild build --arch x86_64 --boot bios --jobs 2`.
   使用 QBuild 构建 BIOS：`sh tools/qbuild/qbuild build --arch x86_64 --boot bios --jobs 2`。
2. Build UEFI with QBuild: `sh tools/qbuild/qbuild build --arch x86_64 --boot uefi --jobs 2`.
   使用 QBuild 构建 UEFI：`sh tools/qbuild/qbuild build --arch x86_64 --boot uefi --jobs 2`。
3. Run the complete host regression suite and ASan/UBSan tests.
   运行完整主机回归套件及 ASan/UBSan 测试。
4. Run BIOS QEMU and UEFI OVMF tests; preserve the serial logs and require the documented Ring 3, user-copy, CPL3 PIT-preemption, process-reclamation and scheduler markers.
   运行 BIOS QEMU 和 UEFI OVMF 测试；保留串口日志，并确认文档要求的 Ring 3、user-copy、CPL3 PIT 抢占、进程回收和调度器标记。
5. Run QFS persistence and crash-consistency tests, distinguishing host fault-injection from physical-disk guarantees.
   运行 QFS 持久化和崩溃一致性测试，并区分主机故障注入测试与真实磁盘保证。
7. Run the Phase 3 process-runtime Ring 3 test and require private CR3, CPL3 entry, syscall echo/return, process exit/page reclamation and scheduler-progress markers. Continue testing protection faults, TSS stack switching, exception frames and fault-safe user copy before claiming complete isolation.
   运行 Phase 3 进程运行时 Ring 3 测试，并确认独立 CR3、CPL3 入口、syscall echo/返回、进程退出/页面回收及调度器推进标志。完整隔离仍需继续验证保护异常、TSS 栈切换、异常栈帧和 fault-safe 用户拷贝。

## 7. Diagnostics to record / 建议记录的诊断信息

For each test run, record:

每次测试建议记录：

- Git commit SHA and branch.
  Git 提交 SHA 和分支。
- Termux/host OS version and CPU architecture.
  Termux/宿主系统版本和 CPU 架构。
- Compiler, linker, objcopy and QEMU versions.
  编译器、链接器、objcopy 和 QEMU 版本。
- Exact command line.
  完整命令行。
- Exit code.
  退出码。
- Full serial output, including the last line before a hang or reset.
  完整串口输出，包括卡死或重启前的最后一行。
- Whether the test was PASS, FAIL, or SKIP.
  测试结论是 PASS、FAIL 还是 SKIP。

## 8. Safety notes / 安全注意事项

Do not enable Ring 3 simply by changing a page-table flag. User access depends on the U/S bit through every paging level, correct address-space contents, supervisor-only kernel mappings, a valid TSS kernel stack, correct exception entry/return frames and a controlled syscall interface. NX also requires CPU feature detection and enabling EFER.NXE before setting NX PTE bits.

不要仅通过修改一个页表标志就启用 Ring 3。用户访问权限取决于每一级页表的 U/S 位、正确的地址空间内容、仅内核可访问的内核映射、有效的 TSS 内核栈、正确的异常入口/返回栈帧，以及受控的系统调用接口。NX 还要求先检测 CPU 特性并启用 EFER.NXE，之后才能设置 PTE 的 NX 位。

This project is experimental. Do not use it as a secure operating system or to store sensitive data.

本项目仍属实验性质，不要将其作为安全操作系统使用，也不要用来存储敏感数据。

<!-- QMjyOS-CI-EXPANSION-2026-11-16 -->

## CI and Test Status — 2026-11-21

Latest commit: `927eb3665cb2a9b83670749ed84e2555709ba255`.
GitHub Actions [Run #19](https://github.com/qmjy592/qmjyOS/actions/runs/44794506369) was still in progress when checked.

| Job | Snapshot result |
|---|---|
| Code and QBuild validation | PASS |
| x86_64 BIOS build and QEMU boot test | PASS |
| x86_64 UEFI build and OVMF boot test | RUNNING |

The overall workflow must not be called green until the UEFI job completes.

### 中文

本次查询时 BIOS Job 已通过，UEFI/OVMF Job 仍在运行。该状态是历史快照，最终结论必须重新检查 GitHub Actions。


## CI Expansion — 2026-11-16

### 新增检查项目

| 检查项目 | 检查内容 |
|---|---|
| Source syntax | Shell/Python 语法检查 |
| Unsupported targets | 不支持的架构/启动组合必须被拒绝 |
| ELF layout | ELF32/ELF64 class、架构、入口和 LOAD 段 |
| QBuild | 配置、构建、模块及测试 |
| ASan/UBSan | 主机端地址和未定义行为检查 |
| QFS | 主机测试和崩溃一致性测试 |
| QEMU | x86_64 BIOS 实际启动检查 |

### 本地执行命令

```bash
cd "$HOME/qmjyOS" || exit 1

bash tools/ci/check_sources.sh

./qbuild build --arch x86_64 --boot bios --jobs 4

bash tools/ci/verify_elf_layout.sh

./qbuild test --arch x86_64 --boot bios

bash tools/ci/run_host_sanitizers.sh

git diff --check
```

### 本地验证记录

用户已确认以上本地检查全部通过。

特别说明：

Termux 当前环境不支持 LeakSanitizer 的
detect_leaks 功能，因此 sanitizer 使用
detect_leaks=0。

ASan/UBSan 检查通过不代表 LeakSanitizer 检查通过，
也不能宣称已经完成全面内存泄漏检测。

### GitHub Actions Run #14

- Commit: 32cee5272d22385c0ac3fca8fee81b5a556585cc
- Run ID: 43826588727
- URL: https://github.com/qmjy592/qmjyOS/actions/runs/43826588727

本轮需要重点核实：

1. Code and QBuild validation。
2. 完整 x86_64 BIOS 构建。
3. ELF layout。
4. QBuild test suite。
5. ASan/UBSan。
6. QFS host/crash consistency。
7. 实际 QEMU BIOS boot。
8. 构建产物上传。

在没有读取最终 workflow 结果之前，
不得把 Run #14 记为全部通过。

### English

The expanded CI pipeline covers source syntax, unsupported
target rejection, ELF layout, QBuild, ASan/UBSan, QFS host
and crash-consistency tests, and actual x86_64 BIOS QEMU boot.

Local checks have passed.

LeakSanitizer is disabled because the current Termux
environment does not support detect_leaks. Memory leak
detection remains unverified.

GitHub Actions Run #14 must be checked for its final result:
https://github.com/qmjy592/qmjyOS/actions/runs/43826588727

Do not report the workflow as fully passing until every
required job and step has completed successfully.


<!-- QBUILD-1.0.0-VALIDATION-2026-11-16 -->

## QBuild 1.0.0 validation / QBuild 1.0.0 验证

QBuild 1.0.0 extends the existing Makefile frontend with safe module configuration changes, hash-verified configuration snapshots and rollback-aware restore, build/test JSON reports, toolchain diagnostics, and a built-in regression suite. Run `./qbuild doctor`, `./qbuild self-test`, and `./qbuild test --arch x86_64 --boot bios --jobs 2`. Build/test logs and reports are stored under the ignored `build/qbuild/reports/`; configuration snapshots are stored under the ignored `build/qbuild/snapshots/`.

QBuild 1.0.0 新增安全模块配置修改、SHA-256 快照与恢复回滚、构建/测试 JSON 报告、工具链诊断和自身回归测试。建议执行 `./qbuild doctor`、`./qbuild self-test`、`./qbuild test --arch x86_64 --boot bios --jobs 2`。构建/测试日志及报告保存在已忽略的 `build/qbuild/reports/`，配置快照保存在已忽略的 `build/qbuild/snapshots/`。

CI currently covers x86_64 + BIOS and an initial x86_64 + UEFI path. A local PASS does not imply GitHub Actions PASS; validate the pushed commit's workflow separately. QBuild 1.0.0 and the qmjyOS system release version are independent.

CI 当前覆盖 x86_64 + BIOS 和初步 x86_64 + UEFI。本地 PASS 不等于 GitHub Actions PASS；推送后必须单独核验对应提交的 CI。QBuild 1.0.0 与 qmjyOS 操作系统发布版本相互独立。

## Phase 3 runtime tests (2026-11-21)

The BIOS QEMU runtime checks now require markers for private PML4 and USER/RW/NX stack readiness, private CR3 activation and CPL3 entry, ELF process exit/page reclamation, the basic privilege transition, and cooperative scheduler progress. The UEFI OVMF runtime checks require the UEFI handoff markers plus the same Phase 3 and scheduler markers.

The host suite adds `test-process-runtime`, `test-scheduler-aspace`, and `test-syscall-x86_64-abi`. These are useful regressions but are not hardware isolation or security proofs. The user-copy implementation performs page prevalidation followed by direct copying; fault-safe recovery remains a known gap.

The review container ran `make -B -j2 all` successfully. QBuild host regressions passed after cleaning stale host binaries, but the complete `test-boot` target could not finish in this container because `llvm-readelf` is unavailable; QEMU is also unavailable here. The user's Termux QEMU BIOS runtime result is recorded separately in `docs/development/PHASE3_RUNTIME_VALIDATION_2026-11-21.md`. Do not label this review-container run as full CI.


## Source snapshot and documentation checks — 2026-12-04

`bash tools/ci/check_sources.sh` works both in a Git checkout and in a source archive without `.git`. `python3 tools/ci/check_docs.py` checks UTF-8 Markdown files, final newlines, fenced code blocks and repository-local links. Both checks are part of GitHub Actions.

The host test suite includes `test-scheduler-policy`, which verifies the separately mapped round-robin scheduler policy. Host test executables are generated under `build/tests/`; CI runs in a fresh runner. On a local checkout, avoid deleting the full build tree merely to refresh host tests. Use the dedicated host-test artifact target only after confirming that the generated test paths contain no user data, then run `sh tools/qbuild/qbuild test --arch x86_64 --boot bios --jobs 2`.

源码包检查：`bash tools/ci/check_sources.sh` 同时支持 Git 工作区和不含 `.git` 的源码压缩包；`python3 tools/ci/check_docs.py` 检查 UTF-8 Markdown、文件末尾换行、代码围栏和仓库内相对链接。两项检查均已接入 GitHub Actions。

主机测试新增 `test-scheduler-policy`，直接验证独立映射的 Round-Robin 调度策略。主机测试可执行文件生成在 `build/tests/` 下；CI 在全新 Runner 中执行。本地仓库不要仅为刷新主机测试就删除整个 build 树。只有确认专用测试产物目录不含用户数据后，才使用对应的主机测试产物清理目标，然后运行 `sh tools/qbuild/qbuild test --arch x86_64 --boot bios --jobs 2`。

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](docs/audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).


## 10. QBuild regression and CI-equivalent checks / QBuild 回归与 CI 等价检查

The maintained CI entry points are:

```sh
python3 tools/ci/check_docs.py
bash tools/ci/check_sources.sh
python3 tools/qbuild/module_plan.py --check
sh tools/qbuild/qbuild test --arch x86_64 --boot bios --jobs 2
bash tools/ci/run_host_sanitizers.sh
bash tools/qfs/run_crash_tests.sh
sh tools/qbuild/qbuild test --arch x86_64 --boot uefi --jobs 2
```

The BIOS QBuild test target includes the BIOS boot/runtime and QFS IDE persistence tests. The UEFI target includes the OVMF boot/runtime test. Run these only when the matching QEMU/OVMF tools are installed. Do not interpret a host-only test pass as a BIOS/UEFI runtime pass, and do not interpret QEMU/OVMF results as physical-hardware compatibility.

当前 CI 使用上述入口执行文档检查、Shell/Python 语法检查、模块计划检查、主机回归、ASan/UBSan、QFS 崩溃一致性，以及 BIOS/UEFI 目标运行测试。BIOS QBuild 测试目标包含 BIOS 启动/运行和 QFS IDE 持久化测试；UEFI 目标包含 OVMF 启动/运行测试。只有安装了对应 QEMU/OVMF 工具时才执行目标运行测试。主机测试通过不等于 BIOS/UEFI 运行通过；QEMU/OVMF 通过也不等于真实硬件兼容性已验收。

The current reported runtime evidence and remaining acceptance gates are tracked in [Phase 3 Closeout Status](docs/development/PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).
