#!/usr/bin/env python3
from pathlib import Path
import re
import shutil
import sys

ROOT = Path.cwd()
COMMIT = "927eb3665cb2a9b83670749ed84e2555709ba255"
RUN_URL = "https://github.com/qmjy592/qmjyOS/actions/runs/44794506369"

FILES = [
    "README.md",
    "PROJECT_OVERVIEW_CN_EN.md",
    "ARCHITECTURE_CN_EN.md",
    "BUILD_AND_TESTING_CN_EN.md",
    "docs/architecture/PHASE2_PHASE3_INTEGRATION.md",
    "docs/roadmap/0.1.0_ACCEPTANCE_CN_EN.md",
    "docs/development/QBUILD_V1.0.0_RELEASE_NOTES_CN_EN.md",
]

STATUS = f"""
## Development and CI Status — 2026-11-21

Current development phase: **Phase 3 — Runtime Integration and Hardening**.

Phase 1 system-foundation work has been accepted. Phase 2 kernel-infrastructure foundations are in place. Phase 3 has an experimental ELF64 process-runtime path, but Phase 3 is not complete and qmjyOS 0.1.0 is not yet release-ready.

### Implemented foundations and limited evidence

- x86_64 BIOS development bootstrap and initial x86_64 UEFI/OVMF path.
- GDT/TSS/IDT, exception-entry, PIC/PIT/IRQ foundations.
- Physical-page allocator, 4 KiB paging manager, and limited kernel-heap foundations.
- ELF64 loader integrated with an experimental process runtime.
- Private page-table root, USER/RW/NX user-stack validation, CR3 activation, and CPL3 entry.
- Test syscall echo/return and exit path, followed by runtime-page reclamation.
- Ring 0 two-task cooperative scheduling; this is not preemptive scheduling.
- VFS/RAMFS foundations, QFS host tests, and QBuild 1.0.0 build/test entry points.

Host tests do not prove hardware TLB behavior or complete isolation.

### Remaining work

- Fault-safe user-copy and comprehensive user-exception recovery.
- Concurrent independent user processes, per-task kernel stacks, and complete process/thread lifecycle.
- Stable, documented production syscall ABI and authorization rules.
- Preemptive scheduling and SMP.
- Complete self-developed QBoot BIOS manager; UEFI hardening and compatibility work.
- Persistent storage, complete driver ecosystem, desktop, installer, recovery, and full bilingual product experience.
- Full security audit and broader hardware/firmware validation.

### GitHub Actions snapshot

- Commit: `{COMMIT}`
- Workflow: [Run #19]({RUN_URL})
- Code and QBuild validation: **PASS**.
- x86_64 BIOS build and QEMU boot test: **PASS**.
- x86_64 UEFI/OVMF job: **RUNNING at the time checked**.

This is a dated snapshot, not a live status. Do not describe the complete workflow as green until the UEFI job completes.

### 中文：当前阶段与 CI 状态

当前重点为**第三阶段：运行时集成与加固**。第一阶段系统骨架已验收，第二阶段内核基础设施已形成基础，第三阶段已经接通实验性的 ELF64 进程运行时路径，但尚未完成。

已建立基础或有限验证的能力包括：x86_64 BIOS 开发引导、初步 UEFI/OVMF 路径、GDT/TSS/IDT、异常入口、PIC/PIT/IRQ、物理页分配器、4 KiB 分页、有限内核堆、ELF64 加载器、实验性进程运行时、私有页表根、用户栈权限检查、CR3 激活、CPL3 入口、测试 syscall、运行时页回收、Ring 0 协作式调度、VFS/RAMFS、QFS 测试和 QBuild 1.0.0。

仍未完成的工作包括 fault-safe user-copy、全面用户异常恢复、多独立进程并发调度、每任务内核栈、完整进程/线程生命周期、生产级 syscall ABI、抢占式调度、SMP、完整 QBoot BIOS 管理器、UEFI 加固、持久化存储、完整驱动生态、桌面、安装器、恢复环境、完整双语体验和全面安全审计。

本次查询时，提交 `{COMMIT}` 对应的 [GitHub Actions Run #19]({RUN_URL}) 中，Code and QBuild validation 已通过，x86_64 BIOS build and QEMU boot test 已通过，UEFI/OVMF Job 仍在运行。因此不能将整个 workflow 标记为全绿。
"""

def read(rel):
    p = ROOT / rel
    if not p.is_file():
        raise RuntimeError(f"文件不存在：{rel}")
    return p.read_text(encoding="utf-8")

def replace_section(text, pattern, replacement, label):
    updated, count = re.subn(pattern, replacement, text, count=1, flags=re.S)
    if count != 1:
        raise RuntimeError(
            f"{label}：预期匹配一个章节，实际匹配 {count} 个；停止修改。"
        )
    return updated

def main():
    if not (ROOT / ".git").exists():
        raise RuntimeError("当前目录不是 Git 仓库。")

    original = {f: read(f) for f in FILES}
    updated = dict(original)

    # README：更新下一阶段方向及旧 CI 状态区。
    p = "README.md"
    s = updated[p]
    s = replace_section(
        s,
        r"## Next development direction / 下一阶段方向[\s\S]*?(?=\n## Repository layout / 仓库结构)",
        """## Current development direction / 当前开发方向

The active focus is **Phase 3 — Runtime Integration and Hardening**.
Phase 1 is accepted; Phase 2 kernel-infrastructure foundations are in place.
Phase 3 has an experimental ELF64 process-runtime path, but is not complete.

Current priorities:

1. Fault-safe user-memory access and user-exception recovery.
2. Per-task kernel stacks and process-runtime scheduler integration.
3. Multiple independent user address spaces and concurrent process scheduling.
4. Stable syscall ABI, validation rules, and authorization.
5. Timer-driven preemption and later SMP.
6. QBoot BIOS completion and UEFI hardening.
7. QEMU regression evidence and security review.

当前重点为第三阶段：运行时集成与加固。第三阶段已有实验性 ELF64 进程运行时路径，但尚未完成。

These are remaining development goals, not claims of completed features.
""",
        "README 开发方向",
    )
    if "<!-- QMjyOS-DOCS-CI-14 -->" in s:
        s = replace_section(
            s,
            r"<!-- QMjyOS-DOCS-CI-14 -->[\s\S]*?(?=\n<!-- QBUILD-1\.0\.0-2026-11-16 -->)",
            "<!-- QMjyOS-DOCS-CI-14 -->\n\n" + STATUS + "\n",
            "README CI 状态",
        )
    else:
        raise RuntimeError("README 缺少 QMjyOS-DOCS-CI-14 标记")
    updated[p] = s

    # 项目总览：保留旧状态作为历史记录，追加当前状态。
    p = "PROJECT_OVERVIEW_CN_EN.md"
    s = updated[p]
    s = s.replace(
        "## Development Status Update — 2026-11-16",
        "## Historical Development Status — 2026-11-16",
    )
    if "## Current Development Status — 2026-11-21" not in s:
        s += "\n\n## Current Development Status — 2026-11-21\n\n" + STATUS
    updated[p] = s

    # 架构文档：追加当前能力边界。
    p = "ARCHITECTURE_CN_EN.md"
    s = updated[p]
    if "## Current Architecture Status — 2026-11-21" not in s:
        s += """

## Current Architecture Status — 2026-11-21

### 中文：当前实现边界

当前已有实验性 ELF64 进程运行时、私有页表根、用户栈权限检查、CR3 激活和 CPL3 入口，并具备测试 syscall 路径及运行时页回收。

这不代表已经具备完整用户空间或安全沙箱。fault-safe user-copy、全面用户异常恢复、多独立用户进程并发调度、每任务内核栈、完整线程生命周期、抢占式调度、SMP 和生产级 syscall ABI 仍未完成。

BIOS bootstrap 不等于完整 QBoot BIOS 管理器。UEFI 仍需兼容性与安全加固。持久化存储、完整驱动生态、桌面、安装器、恢复环境和全面安全审计仍是后续工作。

### English: Current implementation boundaries

The experimental ELF64 process runtime has a private page-table root, user-stack permission checks, CR3 activation, CPL3 entry, test syscall paths, and runtime-page reclamation.

This is not a complete userspace or secure sandbox. Fault-safe user copies, comprehensive user-fault recovery, concurrent independent processes, per-task kernel stacks, full thread lifecycle, preemption, SMP, and a production syscall ABI remain incomplete.

The BIOS bootstrap is not a complete QBoot BIOS manager. UEFI hardening, persistent storage, the complete driver ecosystem, desktop, installer, recovery environment, and full security audit remain outstanding.
"""
    updated[p] = s

    # 构建测试文档：追加 CI 状态。
    p = "BUILD_AND_TESTING_CN_EN.md"
    s = updated[p]
    marker = "<!-- QMjyOS-CI-EXPANSION-2026-11-16 -->"
    if marker not in s:
        raise RuntimeError("构建文档缺少 CI 扩展标记")
    if "## CI and Test Status — 2026-11-21" not in s:
        s = s.replace(
            marker,
            marker + "\n\n" + """## CI and Test Status — 2026-11-21

Latest commit: `""" + COMMIT + """`.
GitHub Actions [Run #19](""" + RUN_URL + """) was still in progress when checked.

| Job | Snapshot result |
|---|---|
| Code and QBuild validation | PASS |
| x86_64 BIOS build and QEMU boot test | PASS |
| x86_64 UEFI build and OVMF boot test | RUNNING |

The overall workflow must not be called green until the UEFI job completes.

### 中文

本次查询时 BIOS Job 已通过，UEFI/OVMF Job 仍在运行。该状态是历史快照，最终结论必须重新检查 GitHub Actions。
"""
        )
    updated[p] = s

    # Phase 2/3 集成文档：旧章节明确标为历史。
    p = "docs/architecture/PHASE2_PHASE3_INTEGRATION.md"
    s = updated[p]
    s = s.replace(
        "## Phase 2 / Phase 3 Status Clarification — 2026-11-16",
        "## Historical Phase 2 / Phase 3 Status Clarification — 2026-11-16",
    )
    if "## Current CI evidence snapshot — 2026-11-21" not in s:
        s += f"""

## Current CI evidence snapshot — 2026-11-21

For commit `{COMMIT}`, [GitHub Actions Run #19]({RUN_URL}) was in progress when checked. Code/QBuild validation and the x86_64 BIOS build/QEMU boot job had succeeded. The UEFI/OVMF job was still running. Re-check the run before making a final CI claim.

对于提交 `{COMMIT}`，查询时 Run #19 仍在运行。代码/QBuild 验证和 BIOS 构建/QEMU 启动已通过，UEFI/OVMF Job 仍在运行。
"""
    updated[p] = s

    # 0.1.0 验收文档：补充当前状态与日期风险。
    p = "docs/roadmap/0.1.0_ACCEPTANCE_CN_EN.md"
    s = updated[p]
    if "## Current CI snapshot — 2026-11-21" not in s:
        s += f"""

## Current CI snapshot — 2026-11-21

For commit `{COMMIT}`, [Run #19]({RUN_URL}) was in progress when checked. Code/QBuild validation and the x86_64 BIOS build/QEMU job passed; the UEFI/OVMF job was still running. Overall CI is not yet confirmed green.

Phase 3 has an experimental private-address-space process runtime. Complete process management, fault-safe user copy, production syscall ABI, preemption, SMP, complete QBoot, release-ready UEFI, desktop/installer/recovery, and security audit remain incomplete.

The 2026-11-28 date is a target, not a guarantee. Revise release scope or date rather than weakening acceptance criteria.
"""
    updated[p] = s

    # QBuild 发布说明：修正旧 CI 状态的表述。
    p = "docs/development/QBUILD_V1.0.0_RELEASE_NOTES_CN_EN.md"
    s = updated[p]
    s = s.replace(
        "GitHub Actions 对应提交的两个 Job 也全部成功。",
        "该历史记录不代表当前提交的 GitHub Actions 状态。"
    )
    if "Run #19" not in s:
        s += f"""

## Current CI note — 2026-11-21

GitHub Actions [Run #19]({RUN_URL}) for commit `{COMMIT}` was in progress when checked. Code/QBuild and BIOS build/QEMU passed; UEFI/OVMF was still running. This is a dated snapshot, not a live status.
"""
    updated[p] = s

    # 所有文件全部校验完成后才开始写入，避免中途锚点失败造成半套修改。
    for rel in FILES:
        if updated[rel] == original[rel]:
            print(f"NOTICE: {rel} 内容未变化")
        if "\x00" in updated[rel]:
            raise RuntimeError(f"{rel} 包含 NUL 字节")

    for rel in FILES:
        if updated[rel] == original[rel]:
            continue
        path = ROOT / rel
        backup = path.with_name(path.name + ".before-doc-sync-20261121")
        if not backup.exists():
            shutil.copy2(path, backup)
        path.write_text(updated[rel], encoding="utf-8", newline="\n")
        print(f"UPDATED: {rel}")

    print("\n七份文档的本地更新步骤已执行。")
    print("接下来请检查 git diff --check 和 git diff --stat。")
    print("本脚本不会自动提交或推送。")

if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
