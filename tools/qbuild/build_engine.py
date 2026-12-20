#!/usr/bin/env python3
"""QBuild 2.0.0 parallel DAG build engine with content-addressed caching."""
from __future__ import annotations
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shlex
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

VERSION = "2.0.0"
ROOT = Path(__file__).resolve().parents[2]
STATE = ROOT / "build/qbuild/engine"
CACHE = STATE / "cache"
ARTIFACTS = STATE / "artifacts.json"
REPORTS = ROOT / "build/qbuild/reports"


def utc_now():
    return datetime.now(timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z")


def digest_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def digest_value(value):
    encoded = json.dumps(value, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(encoded).hexdigest()


def load_json(path):
    with Path(path).open(encoding="utf-8") as stream:
        return json.load(stream)


def atomic_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + f".tmp-{os.getpid()}")
    temporary.write_text(json.dumps(value, ensure_ascii=False, indent=2, sort_keys=True) + "\n",
                         encoding="utf-8")
    temporary.replace(path)


def resolve(path):
    value = Path(path)
    return value if value.is_absolute() else ROOT / value


def compiler_identity(executable):
    try:
        result = subprocess.run([executable, "--version"], cwd=ROOT,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=15, check=False)
        return result.stdout.strip()[:4000] or f"exit:{result.returncode}"
    except (OSError, subprocess.SubprocessError) as error:
        return f"unavailable:{executable}:{type(error).__name__}"


def depfile_inputs(path, cwd=None):
    """Parse the first GCC/Clang dependency rule, including escaped spaces."""
    if not path.is_file():
        return []
    text = path.read_text(encoding="utf-8", errors="replace")
    slash = chr(92)
    text = text.replace(slash + "\r\n", " ").replace(slash + "\n", " ")
    lines = text.splitlines()
    if not lines or ":" not in lines[0]:
        raise ValueError(f"无法解析依赖文件：{path}")
    body = lines[0].split(":", 1)[1]
    try:
        names = shlex.split(body)
    except ValueError as error:
        raise ValueError(f"依赖文件格式错误：{path}: {error}") from error
    base = cwd or ROOT
    return [(base / name).resolve() if not Path(name).is_absolute() else Path(name)
            for name in names]


def task_key(task):
    command = task["command"]
    cwd = resolve(task.get("cwd", "."))
    paths = [resolve(item) for item in task.get("inputs", [])]
    paths.extend(resolve(item) for item in task.get("_dependency_outputs", []))
    if task.get("depfile"):
        paths.extend(depfile_inputs(resolve(task["depfile"]), cwd))
    records = []
    for path in sorted(set(paths), key=str):
        if not path.is_file():
            raise RuntimeError(f"任务输入不存在：{path}")
        display = path.relative_to(ROOT).as_posix() if path.is_relative_to(ROOT) else str(path)
        records.append((display, digest_file(path)))
    compiler = task.get("compiler") or command[0]
    return digest_value({
        "version": VERSION, "command": command, "cwd": str(cwd),
        "environment": task.get("environment", {}),
        "compiler": compiler_identity(str(compiler)), "inputs": records,
    })


def validate_tasks(tasks):
    if not isinstance(tasks, list) or not tasks:
        raise ValueError("tasks 必须是非空数组")
    by_id = {}
    output_owners = {}
    for task in tasks:
        if not isinstance(task, dict):
            raise ValueError("每个任务必须是 JSON 对象")
        ident = task.get("id")
        if not isinstance(ident, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.:-]{0,199}", ident):
            raise ValueError(f"任务 id 非法：{ident!r}")
        if ident in by_id:
            raise ValueError("重复任务 id：" + ident)
        command = task.get("command")
        if not isinstance(command, list) or not command or not all(isinstance(x, str) and x for x in command):
            raise ValueError(f"{ident}: command 必须是非空字符串数组")
        outputs = task.get("outputs")
        if not isinstance(outputs, list) or not outputs or not all(isinstance(x, str) and x for x in outputs):
            raise ValueError(f"{ident}: outputs 必须是非空字符串数组")
        inputs, deps, environment = task.get("inputs", []), task.get("deps", []), task.get("environment", {})
        if not isinstance(inputs, list) or not all(isinstance(x, str) and x for x in inputs):
            raise ValueError(f"{ident}: inputs 格式错误")
        if not isinstance(deps, list) or not all(isinstance(x, str) for x in deps):
            raise ValueError(f"{ident}: deps 格式错误")
        if not isinstance(environment, dict) or not all(
            isinstance(k, str) and isinstance(v, (str, int, float, bool)) for k, v in environment.items()
        ):
            raise ValueError(f"{ident}: environment 必须是简单键值对象")
        if "cwd" in task and not isinstance(task["cwd"], str):
            raise ValueError(f"{ident}: cwd 必须是字符串")
        if "depfile" in task and not isinstance(task["depfile"], str):
            raise ValueError(f"{ident}: depfile 必须是字符串")
        task["deps"], task["inputs"], task["outputs"] = deps, inputs, outputs
        task["environment"] = {str(k): str(v) for k, v in environment.items()}
        for output in outputs:
            normalized = str(resolve(output).resolve())
            if normalized in output_owners:
                raise ValueError(f"产物重复归属：{output} ({output_owners[normalized]} 和 {ident})")
            output_owners[normalized] = ident
        by_id[ident] = task

    for ident, task in by_id.items():
        if len(task["deps"]) != len(set(task["deps"])):
            raise ValueError(f"{ident}: 存在重复依赖任务")
        for dependency in task["deps"]:
            if dependency not in by_id:
                raise ValueError(f"{ident}: 未知依赖任务 {dependency}")

    visiting, visited = set(), set()
    def visit(ident):
        if ident in visiting:
            raise ValueError("任务依赖存在循环：" + ident)
        if ident in visited:
            return
        visiting.add(ident)
        for dependency in by_id[ident]["deps"]:
            visit(dependency)
        visiting.remove(ident)
        visited.add(ident)
    for ident in by_id:
        visit(ident)
    # Downstream cache keys must include the exact artifacts produced by their
    # direct prerequisites; otherwise a changed object could leave a stale link.
    for ident, task in by_id.items():
        task["_dependency_outputs"] = [
            output for dependency in task["deps"]
            for output in by_id[dependency]["outputs"]
        ]
    return by_id


def outputs_valid(task):
    for output in task["outputs"]:
        path = resolve(output)
        if not path.is_file() or path.stat().st_size <= 0:
            return False
    return True


def cache_path(ident):
    safe = re.sub(r"[^A-Za-z0-9_.-]", "_", ident)[:80]
    suffix = hashlib.sha256(ident.encode("utf-8")).hexdigest()[:12]
    return CACHE / f"{safe}-{suffix}.json"


def execute_task(task, force=False):
    ident = task["id"]
    key = task_key(task)
    cache_file = cache_path(ident)
    old = None
    if cache_file.is_file():
        try:
            old = load_json(cache_file)
        except (OSError, ValueError, TypeError):
            old = None
    cached_artifacts = old.get("artifacts", []) if isinstance(old, dict) else []
    expected = [str(resolve(item)) for item in task["outputs"]]
    cached_valid = (
        isinstance(cached_artifacts, list)
        and [item.get("path") for item in cached_artifacts if isinstance(item, dict)] == expected
        and len(cached_artifacts) == len(expected)
        and all(resolve(item["path"]).is_file()
                and resolve(item["path"]).stat().st_size == item.get("size")
                and digest_file(resolve(item["path"])) == item.get("sha256")
                for item in cached_artifacts)
    )
    if not force and isinstance(old, dict) and old.get("key") == key and outputs_valid(task) and cached_valid:
        return {"id": ident, "status": "CACHED", "key": key, "artifacts": cached_artifacts}

    cwd = resolve(task.get("cwd", "."))
    cwd.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    environment.update(task.get("environment", {}))
    started = time.monotonic()
    result = subprocess.run(task["command"], cwd=cwd, env=environment, check=False)
    if result.returncode:
        raise RuntimeError(f"任务 {ident} 失败，退出码 {result.returncode}")
    if not outputs_valid(task):
        raise RuntimeError(f"任务 {ident} 成功退出，但产物缺失或为空")
    artifacts = []
    for output in task["outputs"]:
        path = resolve(output)
        artifacts.append({"path": str(path), "size": path.stat().st_size, "sha256": digest_file(path)})
    # Include newly generated depfile dependencies in the initial cache key.
    final_key = task_key(task)
    atomic_json(cache_file, {"key": final_key, "artifacts": artifacts})
    return {"id": ident, "status": "BUILT", "key": final_key,
            "duration_seconds": round(time.monotonic() - started, 3), "artifacts": artifacts}


def build(args):
    manifest_path = resolve(args.manifest)
    manifest = load_json(manifest_path)
    if not isinstance(manifest, dict) or manifest.get("schema_version") not in (1, 2):
        raise ValueError("构建清单 schema_version 不受支持")
    by_id = validate_tasks(manifest.get("tasks"))
    jobs = args.jobs
    if jobs < 1:
        raise ValueError("--jobs 必须大于 0")

    CACHE.mkdir(parents=True, exist_ok=True)
    REPORTS.mkdir(parents=True, exist_ok=True)
    build_id = str(time.time_ns())
    started_clock, started_at = time.monotonic(), utc_now()
    atomic_json(ARTIFACTS, {"format": 1, "qbuild_version": VERSION,
                            "build_id": build_id, "status": "running", "artifacts": []})
    pending, completed, failed = set(by_id), {}, None
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        running = {}
        while pending or running:
            if failed is None:
                ready = sorted(ident for ident in pending
                               if all(dependency in completed for dependency in by_id[ident]["deps"]))
                while ready and len(running) < jobs:
                    ident = ready.pop(0)
                    pending.remove(ident)
                    running[pool.submit(execute_task, by_id[ident], args.force)] = ident
            if not running:
                break
            done, _ = concurrent.futures.wait(running, return_when=concurrent.futures.FIRST_COMPLETED)
            for future in done:
                ident = running.pop(future)
                try:
                    completed[ident] = future.result()
                    print(f"[{completed[ident]['status']}] {ident}", flush=True)
                except Exception as error:
                    if failed is None:
                        failed = f"{ident}: {error}"
                        for other in running:
                            other.cancel()

    report = {
        "schema": 2, "qbuild_version": VERSION, "kind": "engine-build",
        "build_id": build_id, "status": "failed" if failed else "passed",
        "return_code": 1 if failed else 0, "started_at": started_at, "finished_at": utc_now(),
        "duration_seconds": round(time.monotonic() - started_clock, 3),
        "manifest": str(manifest_path), "jobs": jobs, "task_count": len(by_id),
        "completed_count": len(completed), "tasks": list(completed.values()),
        "failed": failed, "blocked": sorted(pending),
    }
    report_path = REPORTS / f"engine-{build_id}.json"
    atomic_json(report_path, report)
    if failed:
        atomic_json(ARTIFACTS, {"format": 1, "qbuild_version": VERSION,
                                "build_id": build_id, "status": "failed", "artifacts": []})
        print("BUILD FAILED:", failed, file=sys.stderr)
        print("ENGINE REPORT:", report_path)
        return 1
    artifacts = [item for result in completed.values() for item in result.get("artifacts", [])]
    atomic_json(ARTIFACTS, {"format": 1, "qbuild_version": VERSION,
                            "build_id": build_id, "status": "passed", "artifacts": artifacts})
    print(f"BUILD PASS: {len(completed)} tasks; report={report_path}")
    return 0


def verify(_args=None):
    if not ARTIFACTS.is_file():
        raise RuntimeError("尚无构建产物清单；请先运行 qbuild build")
    manifest = load_json(ARTIFACTS)
    if not isinstance(manifest, dict) or manifest.get("status") != "passed":
        raise RuntimeError("最近一次构建未通过，拒绝验证旧产物")
    artifacts = manifest.get("artifacts")
    if not isinstance(artifacts, list) or not artifacts:
        raise RuntimeError("构建产物清单为空或格式错误")
    errors = []
    for item in artifacts:
        if not isinstance(item, dict) or not all(key in item for key in ("path", "size", "sha256")):
            errors.append("INVALID artifact record")
            continue
        path = resolve(item["path"])
        if not path.is_file():
            errors.append("MISSING " + str(item["path"]))
        elif path.stat().st_size != item["size"]:
            errors.append("SIZE-MISMATCH " + str(item["path"]))
        elif digest_file(path) != item["sha256"]:
            errors.append("HASH-MISMATCH " + str(item["path"]))
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print(f"ARTIFACT VERIFY PASS: {len(artifacts)} files")
    return 0


def main():
    parser = argparse.ArgumentParser(description="QBuild 2.0.0 build engine")
    sub = parser.add_subparsers(dest="action", required=True)
    command = sub.add_parser("build")
    command.add_argument("--manifest", required=True)
    command.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    command.add_argument("--force", action="store_true")
    command.set_defaults(func=build)
    check = sub.add_parser("verify")
    check.set_defaults(func=verify)
    args = parser.parse_args()
    try:
        return args.func(args)
    except (OSError, ValueError, KeyError, TypeError, RuntimeError, subprocess.SubprocessError) as error:
        print("QBuild:", error, file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
