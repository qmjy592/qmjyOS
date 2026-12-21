#!/usr/bin/env python3
"""QBuild 2.0.0 adapter: module plan -> parallel object DAG -> final link."""
import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "tools/qbuild/build_engine.py"
MODULE_PLAN = ROOT / "tools/qbuild/module_plan.py"
MANIFEST = ROOT / "build/qbuild/engine/kernel-tasks.json"
MODULE_MK = ROOT / "build/modules.mk"


def run(command):
    print("+", " ".join(map(str, command)), flush=True)
    return subprocess.run(command, cwd=ROOT, check=False).returncode


def capture(command):
    result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True, check=False)
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or "命令失败：" + " ".join(command))
    return result.stdout


def compiler_fingerprint():
    names = ["clang", "ld.lld", "llvm-objcopy", "lld-link", "make"]
    for variable in ("UEFI_CC", "UEFI_LD"):
        custom = os.environ.get(variable)
        if custom and custom not in names:
            names.append(custom)
    versions = {}
    for name in names:
        executable = shutil.which(name)
        if not executable and Path(name).is_file():
            executable = str(Path(name).resolve())
        if not executable:
            versions[name] = "not-found"
            continue
        result = subprocess.run([executable, "--version"], cwd=ROOT,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, check=False)
        versions[name] = (result.stdout.strip() or f"exit:{result.returncode}")
    if versions.get("clang") == "not-found":
        raise RuntimeError("找不到 clang")
    return json.dumps(versions, sort_keys=True)


def inherited_build_environment():
    # Makefile conditionals and command-line overrides affect generated code.
    names = ("SMP_SCHED", "QBOOT_DEFAULT_ENTRY", "MAKEFLAGS", "UEFI_CC", "UEFI_LD")
    return {name: os.environ[name] for name in names if name in os.environ}


def planner_args(selected, boot):
    command = [sys.executable, str(MODULE_PLAN), "--boot", boot]
    for module in selected:
        command.extend(["--module", module])
    return command


def generate_manifest(boot, jobs, selected):
    if boot == "uefi":
        linker = os.environ.get("UEFI_LD", "lld-link").split()[0]
        if not shutil.which(linker) and not Path(linker).is_file():
            raise RuntimeError("UEFI 构建需要 lld-link（或设置有效的 UEFI_LD）")
    if run([sys.executable, str(MODULE_PLAN), "--check"]):
        raise RuntimeError("模块计划检查失败")
    full_build = not selected or boot == "uefi"
    if full_build and run([sys.executable, str(MODULE_PLAN), "--make", "--boot", boot]):
        raise RuntimeError("模块 Makefile 生成失败")

    raw = capture(planner_args([] if full_build else selected, boot) + ["--objects-json"])
    object_plan = json.loads(raw)
    objects = object_plan.get("objects", [])
    if not isinstance(objects, list):
        raise RuntimeError("模块计划对象清单格式错误")

    compiler = shutil.which("clang") or "clang"
    fingerprint = compiler_fingerprint()
    inherited_environment = inherited_build_environment()
    object_inputs = ["Makefile", "tools/qbuild/build_engine.py"]
    final_inputs = [
        "Makefile", "config/modules.conf", "config/modules.dep",
        "config/modules.status", "tools/qbuild/module_plan.py",
        "tools/qbuild/build_engine.py", "tools/qbuild/kernel_build.py",
    ]
    if MODULE_MK.is_file():
        final_inputs.append("build/modules.mk")

    tasks = []
    for item in objects:
        if not isinstance(item, dict):
            raise RuntimeError("对象清单含有非法条目")
        bits = item.get("bits")
        if boot == "uefi" and bits != 64:
            continue
        if boot == "bios" and bits not in (32, 64):
            continue
        target, source, module = item.get("output"), item.get("source"), item.get("module")
        if not all(isinstance(value, str) and value for value in (target, source, module)):
            raise RuntimeError("对象映射缺少 module/source/output")
        path = Path(target)
        if path.is_absolute() or ".." in path.parts or not target.endswith(".o"):
            raise RuntimeError("非法对象路径：" + target)
        ident = "object-" + target.replace("/", "_").replace(".", "_")
        tasks.append({
            "id": ident,
            "command": ["make", "-s", "-B", "-o", "build/modules.mk", target],
            "cwd": ".", "compiler": compiler,
            "inputs": object_inputs + [source],
            "depfile": target[:-2] + ".d", "outputs": [target],
            "environment": {
                "QBUILD_COMPILER_FINGERPRINT": fingerprint,
                "QBUILD_OBJECT_TARGET": target, "QBUILD_MODULE": module,
                **inherited_environment,
            },
            "deps": [],
        })
    if not tasks:
        raise RuntimeError("模块计划没有可构建的对象任务")
    if len({task["outputs"][0] for task in tasks}) != len(tasks):
        raise RuntimeError("模块计划存在重复对象目标")

    if full_build:
        dependencies = [task["id"] for task in tasks]
        if boot == "bios":
            final_command = ["make", "-B", "-o", "build/modules.mk"]
            for task in tasks:
                final_command.extend(["-o", task["outputs"][0]])
            final_command.extend([f"-j{jobs}", "all"])
            final_outputs = ["kernel.elf", "kernel64.elf", "kernel64.bin", "kernel64.o"]
        else:
            final_command = ["make", "-B", "-o", "build/modules.mk"]
            for task in tasks:
                final_command.extend(["-o", task["outputs"][0]])
            final_command.extend([f"-j{jobs}", "qboot-uefi"])
            final_outputs = [
                "kernel64-uefi.elf",
                "build/qboot-uefi/esp/EFI/BOOT/BOOTX64.EFI",
                "build/qboot-uefi/esp/EFI/QMJYOS/KERNEL64-UEFI.ELF",
                "build/qboot-uefi/esp/EFI/QMJYOS/BOOT.CFG",
            ]
        tasks.append({
            "id": "final-link-" + boot, "command": final_command, "cwd": ".",
            "compiler": compiler,
            "inputs": final_inputs + ["linker64.ld", "linker32.ld"] +
                (["boot/uefi/efi_main.c", "boot/common/qboot_config.c",
                  "kernel/core/boot_info.c", "tools/qboot/make_config.py",
                  "tests/boot/test_uefi_pe.py",
                  "tests/boot/test_uefi_elf_layout.py"] if boot == "uefi" else []),
            "outputs": final_outputs,
            "environment": {
                "QBUILD_COMPILER_FINGERPRINT": fingerprint,
                **inherited_environment,
            },
            "deps": dependencies,
        })

    manifest = {
        "schema_version": 2,
        "description": "QBuild 2.0.0 x86_64 " + boot + " object and final-link DAG",
        "boot": boot, "object_count": len(tasks) - (1 if full_build else 0),
        "tasks": tasks,
    }
    MANIFEST.parent.mkdir(parents=True, exist_ok=True)
    temporary = MANIFEST.with_name(MANIFEST.name + ".tmp")
    temporary.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    temporary.replace(MANIFEST)
    print("DAG TASKS:", len(tasks))
    print("OBJECT TASKS:", manifest["object_count"])
    print("MANIFEST:", MANIFEST.relative_to(ROOT))
    return manifest


def invalidate_artifact_manifest():
    path = ROOT / "build/qbuild/engine/artifacts.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(json.dumps({
        "format": 1, "qbuild_version": "2.0.0",
        "status": "running", "artifacts": [],
    }, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    temporary.replace(path)


def main():
    parser = argparse.ArgumentParser(description="QBuild 2.0.0 kernel build adapter")
    parser.add_argument("--boot", choices=("bios", "uefi"), default="bios")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--force", action="store_true")
    parser.add_argument("--plan-only", action="store_true")
    parser.add_argument("--module", action="append", default=[])
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs 必须大于 0")
    if args.boot == "uefi" and args.module and any(
        module not in {"QBOOT", "QBOOT_UEFI"} for module in args.module
    ):
        parser.error("UEFI 构建需要完整内核映像；不能指定局部内核模块")
    try:
        if not args.plan_only:
            invalidate_artifact_manifest()
        manifest = generate_manifest(args.boot, args.jobs, args.module)
        if args.plan_only:
            print("PLAN PASS:", len(manifest["tasks"]), "DAG tasks")
            return 0
        command = [sys.executable, str(ENGINE), "build", "--manifest", str(MANIFEST),
                   "--jobs", str(args.jobs)]
        if args.force:
            command.append("--force")
        if run(command):
            print("QBUILD 2.0.0 DAG BUILD FAILED", file=sys.stderr)
            return 1
        if run([sys.executable, str(ENGINE), "verify"]):
            print("QBUILD 2.0.0 ARTIFACT VERIFY FAILED", file=sys.stderr)
            return 1
        print("QBUILD 2.0.0 KERNEL BUILD PASS")
        return 0
    except (OSError, ValueError, RuntimeError, json.JSONDecodeError) as error:
        print("QBUILD KERNEL:", error, file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
