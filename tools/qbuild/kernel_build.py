#!/usr/bin/env python3
"""QBuild 2.0.0 adapter: module plan -> parallel objects -> Make final link."""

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


def compiler_fingerprint():
    compiler = shutil.which("clang")
    if not compiler:
        raise RuntimeError("找不到 clang")
    result = subprocess.run(
        [compiler, "--version"],
        cwd=ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    if result.returncode:
        raise RuntimeError("无法读取 clang 版本")
    return result.stdout.strip()


def collect_inputs():
    extensions = {".c", ".h", ".S", ".s", ".inc", ".ld"}
    excluded = {".git", "build", "__pycache__"}
    files = set()

    for path in ROOT.rglob("*"):
        if not path.is_file():
            continue
        relative = path.relative_to(ROOT)
        if any(part in excluded for part in relative.parts):
            continue
        if path.suffix in extensions:
            files.add(relative.as_posix())

    required = [
        "Makefile",
        "config/modules.conf",
        "config/modules.dep",
        "config/modules.status",
        "tools/qbuild/module_plan.py",
        "tools/qbuild/build_engine.py",
    ]
    files.update(required)

    if not MODULE_MK.is_file():
        raise RuntimeError("缺少 build/modules.mk")

    files.add("build/modules.mk")

    missing = [name for name in files if not (ROOT / name).is_file()]
    if missing:
        raise RuntimeError("构建输入缺失：" + ", ".join(sorted(missing)))

    return sorted(files)


def generate_manifest():
    if run([sys.executable, str(MODULE_PLAN), "--check"]):
        raise RuntimeError("模块计划检查失败")

    if run([sys.executable, str(MODULE_PLAN), "--make"]):
        raise RuntimeError("模块 Makefile 生成失败")

    result = subprocess.run(
        [sys.executable, str(MODULE_PLAN), "--objects"],
        cwd=ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    if result.returncode:
        raise RuntimeError("读取模块对象列表失败：" + result.stderr)

    objects = [
        line.strip()
        for line in result.stdout.splitlines()
        if line.strip().endswith(".o")
    ]

    if not objects:
        raise RuntimeError("模块计划没有生成对象目标")

    if len(objects) != len(set(objects)):
        raise RuntimeError("模块计划存在重复对象目标")

    inputs = collect_inputs()
    fingerprint = compiler_fingerprint()
    tasks = []

    for index, target in enumerate(objects):
        if target.startswith("/") or ".." in Path(target).parts:
            raise RuntimeError("非法对象路径：" + target)

        depfile = target[:-2] + ".d"

        tasks.append({
            "id": "object-" + target.replace("/", "_").replace(".", "_"),
            "command": [
                "make",
                "-s",
                "-B",
                "-o",
                "build/modules.mk",
                target,
            ],
            "cwd": ".",
            "inputs": inputs,
            "depfile": depfile,
            "outputs": [target],
            "environment": {
                "QBUILD_COMPILER_FINGERPRINT": fingerprint,
                "QBUILD_OBJECT_TARGET": target,
            },
            "deps": [],
        })

    manifest = {
        "schema_version": 1,
        "description": "QBuild 2.0.0 kernel object build",
        "object_count": len(tasks),
        "tasks": tasks,
    }

    MANIFEST.parent.mkdir(parents=True, exist_ok=True)
    temp = MANIFEST.with_suffix(".json.tmp")
    temp.write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )
    temp.replace(MANIFEST)

    print("OBJECT TASKS:", len(tasks))
    print("INPUT FILES PER TASK:", len(inputs))
    print("MANIFEST:", MANIFEST.relative_to(ROOT))
    return len(tasks)


def main():
    parser = argparse.ArgumentParser(
        description="QBuild 2.0.0 kernel build adapter"
    )
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--force", action="store_true")
    parser.add_argument("--plan-only", action="store_true")
    args = parser.parse_args()

    if args.jobs < 1:
        parser.error("--jobs 必须大于 0")

    try:
        count = generate_manifest()

        if args.plan_only:
            print("PLAN PASS:", count, "object tasks")
            return 0

        engine_command = [
            sys.executable,
            str(ENGINE),
            "build",
            "--manifest",
            str(MANIFEST),
            "--jobs",
            str(args.jobs),
        ]
        if args.force:
            engine_command.append("--force")

        if run(engine_command):
            print("OBJECT BUILD FAILED; final link skipped.", file=sys.stderr)
            return 1

        print("===== FINAL LINK =====", flush=True)
        if run(["make", "-j" + str(args.jobs), "all"]):
            print("FINAL LINK FAILED", file=sys.stderr)
            return 1

        kernel = ROOT / "kernel.elf"
        if not kernel.is_file() or kernel.stat().st_size == 0:
            raise RuntimeError("最终 kernel.elf 缺失或为空")

        print("QBUILD 2.0.0 KERNEL BUILD PASS")
        print("KERNEL:", kernel.relative_to(ROOT))
        print("OBJECT TASKS:", count)
        return 0

    except (OSError, ValueError, RuntimeError, json.JSONDecodeError) as error:
        print("QBUILD KERNEL:", error, file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
