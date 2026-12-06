> **Historical milestone record:** This document preserves the 2026-11-21 validation snapshot. For the later 2026-12-07 BIOS/UEFI runtime results and current acceptance boundaries, see [Phase 3 Closeout Status](PHASE3_CLOSEOUT_2026-12-07_CN_EN.md).

# qmjyOS Phase 3 Runtime Validation / 第三阶段运行时验收

**Date:** 2026-11-21

**Target:** x86_64 BIOS development boot, QEMU runtime
**Status:** User-reported QEMU runtime PASS; host regression PASS in review container; GitHub CI pending after sync.

## Verified path / 已验证路径

1. ELF64 image is loaded through the process runtime.
2. A private PML4/address-space root is prepared.
3. User stack permissions are checked as USER/RW/NX.
4. Private CR3 is activated before CPL3 entry.
5. The Ring 3 probe exercises `int 0x80` echo/return and exit.
6. Process exit restores the kernel execution context and reclaims runtime pages.
7. The Ring 0 cooperative scheduler continues after the test. This statement records the 2026-11-21 runtime and is historical; the 2026-11-22 implementation batch adds PIT-driven preemption separately.
8. The 2026-11-22 source update adds a bounded Ring 3 `write` call. It is not considered runtime-accepted until a fresh QEMU serial log contains `[Ring 3] Checked write syscall via user-copy: PASS.`

## User-reported QEMU BIOS markers

The latest serial log reported by the user contains these successful markers:

```text
[Ring 3] Private PML4 and USER/RW/NX stack: ready.
[Ring 3] Private CR3 activated. Entering CPL3.
[Ring 3] ELF process exit and page reclamation: PASS.
[Ring 3] Basic privilege transition: PASS.
```

**Evidence note:** the original serial log itself was not included in the uploaded source review archive. This entry preserves the reported markers, not a replayed log artifact.

## Host regression targets

- `make test-process-runtime` — ELF process runtime/address-space setup and lifecycle.
- `make test-scheduler-aspace` — task/address-space CR3 handling under host harness.
- `make test-syscall-x86_64-abi` — syscall trap-frame register and ABI mapping.

The QBuild suite includes these tests. Host PASS does not prove CPU page-table hardware behavior or all concurrent edge cases.

## CI coverage to be updated

- Build host-test executables on the runner; never execute checked-in Android ARM64 test binaries.
- BIOS QEMU serial checks must require all Phase 3 runtime markers and scheduler progress.
- UEFI OVMF checks must require UEFI handoff markers, the same Phase 3 runtime markers, and scheduler progress.
- Upload serial/debug logs and QBuild test reports as workflow artifacts.

## Known remaining work / 尚未完成

- The initial #PF fault-fixup and process copy-from-user path have host coverage; broader copy-to-user, invalid mapping race, and complete user exception recovery remain open.
- The bounded `write` syscall is present in source but its new embedded Ring 3 execution awaits fresh BIOS/UEFI QEMU runtime evidence.
- Concurrent independent user processes and scheduler integration with separate task execution/CPL3 interrupt stacks.
- Dynamic process/thread preemption and SMP; only the fixed two-task Ring 0 demo has PIT-driven preemption in source.
- Stable, documented production syscall ABI and authorization beyond the initial console-write call.
- Full security audit and broader hardware/firmware compatibility.

## Historical review-container checks (2026-11-21)

- `make -B -j2 all`: PASS.
- QBuild self-test (17 tests): PASS.
- QBuild configuration/module plan at that historical review: PASS (58 modules; 22 source mappings; 17 in the build plan).
- All host regression targets: PASS after rebuilding into `build/tests/host/`; this also removes the architecture-mismatch risk from tracked Android ARM64 binaries.
- `tools/ci/run_host_sanitizers.sh`: PASS (ASan + UBSan; LeakSanitizer not enabled).
- Phase 3 marker contract, BIOS NXE test, QBoot GDT/early-IDT test: PASS.
- UEFI ELF64 layout test: PASS (3 page-aligned, non-overlapping PT_LOAD segments).
- BIOS ELF/boot static verifier: PASS using host `readelf`/`nm` compatibility wrappers because the container lacks `llvm-readelf`/`llvm-nm`; QBoot BIOS image builder: PASS.
- The historical UEFI review created `BOOTX64.EFI` and `kernel64-uefi.elf`; its final inspection command stopped because `llvm-readobj` was unavailable. This was later superseded by the 2026-12-04 successful PE and ELF layout checks below.
- QEMU runtime: not executed in the review container (QEMU unavailable).
- GitHub Actions: not yet run for this snapshot.


## Re-audit status — 2026-12-04

The clean host regression suite passed in the review environment, including process-runtime, scheduler address-space, user-access fault-frame, syscall ABI and round-robin scheduler policy tests. A new `test-usercopy-source` static contract target also checks the assembly copy spans, #PF error-code entry, C fixup range and exception-resume sentinel. BIOS and UEFI images also built successfully; the UEFI PE/COFF application and kernel ELF PT_LOAD layout checks passed. The new `test-scheduler-policy` target directly tests the extracted round-robin selector and five-tick quantum policy. The QFS crash-consistency suite passed its create/write/remove/format/recovery fault-injection matrix. The expanded ASan/UBSan run also passed after a test-fixture out-of-bounds end-pointer calculation was corrected in `tests/kernel/process_runtime_test.c`.

The latest user-provided BIOS serial output still showed `[Usercopy] ... FAIL` before any Ring 3 process markers. This source update corrects the status variable type, replaces the broad page scan with a deterministic unmapped user-range probe, tests read and write fault recovery, and prints a numeric status on failure. These are source changes only; they are not runtime acceptance. This environment does not contain `qemu-system-x86_64` or OVMF, so BIOS and UEFI runtime markers remain pending a fresh CI run.

本次复审环境中，清理历史主机测试二进制后，进程运行时、调度器地址空间、user-access 异常帧、系统调用 ABI 和 Round-Robin 调度策略等主机回归测试均通过；新增 `test-usercopy-source` 静态契约目标，检查汇编拷贝范围、#PF 错误码入口、C 修复范围和异常恢复 sentinel；BIOS 与 UEFI 构建通过，UEFI PE/COFF 和 ELF PT_LOAD 布局检查通过。新增 `test-scheduler-policy` 直接验证轮转选择和五 tick 时间片策略；QFS 断电一致性测试通过 create/write/remove/format/recovery 故障注入矩阵。扩展 ASan/UBSan 还发现并修复了 `tests/kernel/process_runtime_test.c` 测试夹具中二维数组末尾指针计算的越界 UB，修复后 sanitizer 重新通过。

用户最近提供的 BIOS 串口输出仍显示 usercopy 自测试失败，且尚未出现 Ring 3 进程标记。本次源码修改已纠正状态变量类型、使用确定的未映射用户地址进行探测、覆盖读写故障恢复，并在失败时输出数值状态码。但这些只是源码修改，不是运行时验收。当前环境缺少 `qemu-system-x86_64` 和 OVMF，BIOS/UEFI 运行标记仍需通过新一轮 CI 验证。

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](../audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).
