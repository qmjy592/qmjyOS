#!/usr/bin/env python3
"""QBuild 2.0.0 parallel DAG build engine."""
import argparse
import concurrent.futures
import hashlib
import json
import os
import shlex
import subprocess
import sys
import time
from pathlib import Path

VERSION = "2.0.0"
ROOT = Path(__file__).resolve().parents[2]
STATE = ROOT / "build/qbuild/engine"
CACHE = STATE / "cache"
ARTIFACTS = STATE / "artifacts.json"
REPORTS = ROOT / "build/qbuild/reports"


def digest_file(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def digest_value(value):
    return hashlib.sha256(
        json.dumps(value, sort_keys=True, separators=(",", ":")).encode()
    ).hexdigest()


def load_json(path):
    with Path(path).open(encoding="utf-8") as stream:
        return json.load(stream)


def atomic_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix(path.suffix + ".tmp")
    temp.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n",
                    encoding="utf-8")
    temp.replace(path)


def resolve(path):
    value = Path(path)
    return value if value.is_absolute() else ROOT / value


def compiler_identity(command):
    executable = command[0]
    try:
        result = subprocess.run(
            [executable, "--version"], cwd=ROOT,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, timeout=15, check=False
        )
        return result.stdout.strip()[:4000]
    except (OSError, subprocess.SubprocessError):
        return "unavailable:" + executable


def depfile_inputs(path):
    """Read the first GCC/Clang dependency rule and ignore -MP phony rules."""
    path = Path(path)
    if not path.is_file():
        return []

    text = path.read_text(encoding="utf-8", errors="replace")
    slash = chr(92)
    text = text.replace(slash + "\r\n", " ")
    text = text.replace(slash + "\n", " ")

    lines = text.splitlines()
    if not lines or ":" not in lines[0]:
        return []

    body = lines[0].split(":", 1)[1]
    try:
        names = shlex.split(body)
    except ValueError:
        names = body.split()

    return [resolve(name) for name in names]



def task_key(task):
    command = task["command"]
    paths = [resolve(x) for x in task.get("inputs", [])]
    depfile = task.get("depfile")
    if depfile:
        paths += depfile_inputs(resolve(depfile))
    records = []
    for path in sorted(set(paths), key=str):
        if not path.is_file():
            raise RuntimeError(f"任务输入不存在：{path}")
        records.append((str(path.relative_to(ROOT) if path.is_relative_to(ROOT)
                             else path), digest_file(path)))
    return digest_value({
        "version": VERSION,
        "command": command,
        "cwd": str(resolve(task.get("cwd", "."))),
        "environment": task.get("environment", {}),
        "compiler": compiler_identity(command),
        "inputs": records,
    })


def validate_tasks(tasks):
    if not isinstance(tasks, list) or not tasks:
        raise ValueError("tasks 必须是非空数组")
    by_id = {}
    for task in tasks:
        if not isinstance(task, dict):
            raise ValueError("任务必须是 JSON 对象")
        ident = task.get("id")
        command = task.get("command")
        if not isinstance(ident, str) or not ident:
            raise ValueError("每个任务必须有非空 id")
        if ident in by_id:
            raise ValueError("重复任务 id：" + ident)
        if not isinstance(command, list) or not command or not all(
            isinstance(x, str) for x in command
        ):
            raise ValueError(f"{ident}: command 必须是字符串数组")
        outputs = task.get("outputs", [])
        if not isinstance(outputs, list) or not outputs:
            raise ValueError(f"{ident}: outputs 必须是非空数组")
        task.setdefault("deps", [])
        task.setdefault("inputs", [])
        if not all(isinstance(x, str) for x in task["deps"]):
            raise ValueError(f"{ident}: deps 格式错误")
        by_id[ident] = task

    for ident, task in by_id.items():
        for dep in task["deps"]:
            if dep not in by_id:
                raise ValueError(f"{ident}: 未知依赖任务 {dep}")

    visiting, visited = set(), set()

    def visit(ident):
        if ident in visiting:
            raise ValueError("任务依赖存在循环：" + ident)
        if ident in visited:
            return
        visiting.add(ident)
        for dep in by_id[ident]["deps"]:
            visit(dep)
        visiting.remove(ident)
        visited.add(ident)

    for ident in by_id:
        visit(ident)
    return by_id


def outputs_valid(task):
    outputs = [resolve(x) for x in task["outputs"]]
    return all(path.is_file() and path.stat().st_size >= 0 for path in outputs)


def execute_task(task, force=False):
    ident = task["id"]
    key = task_key(task)
    cache_file = CACHE / (ident.replace("/", "_") + ".json")
    old = None
    if cache_file.is_file():
        try:
            old = load_json(cache_file)
        except (OSError, ValueError):
            old = None

    cached_artifacts = old.get("artifacts", []) if old else []
    cached_valid = (
        len(cached_artifacts) == len(task["outputs"])
        and all(
            resolve(item["path"]).is_file()
            and digest_file(resolve(item["path"])) == item["sha256"]
            for item in cached_artifacts
        )
    )
    if (not force and old and old.get("key") == key
            and outputs_valid(task) and cached_valid):
        return {
            "id": ident,
            "status": "CACHED",
            "key": key,
            "artifacts": cached_artifacts,
        }

    cwd = resolve(task.get("cwd", "."))
    cwd.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update({str(k): str(v) for k, v in task.get("environment", {}).items()})
    start = time.time()
    result = subprocess.run(
        task["command"], cwd=cwd, env=env, check=False
    )
    if result.returncode:
        raise RuntimeError(
            f"任务 {ident} 失败，退出码 {result.returncode}"
        )
    if not outputs_valid(task):
        raise RuntimeError(f"任务 {ident} 成功退出，但产物缺失")
    artifacts = []
    for item in task["outputs"]:
        path = resolve(item)
        artifacts.append({
            "path": str(path.relative_to(ROOT) if path.is_relative_to(ROOT)
                        else path),
            "size": path.stat().st_size,
            "sha256": digest_file(path),
        })
    atomic_json(cache_file, {"key": key, "artifacts": artifacts})
    return {
        "id": ident, "status": "BUILT", "key": key,
        "duration_seconds": round(time.time() - start, 3),
        "artifacts": artifacts,
    }


def build(args):
    manifest = load_json(resolve(args.manifest))
    by_id = validate_tasks(manifest["tasks"])
    pending = set(by_id)
    completed = {}
    failed = None
    CACHE.mkdir(parents=True, exist_ok=True)
    jobs = max(1, args.jobs)

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        running = {}
        while pending or running:
            ready = sorted(
                ident for ident in pending
                if all(dep in completed for dep in by_id[ident]["deps"])
            )
            while ready and len(running) < jobs:
                ident = ready.pop(0)
                pending.remove(ident)
                future = pool.submit(execute_task, by_id[ident], args.force)
                running[future] = ident
            if not running:
                if pending:
                    raise RuntimeError("任务图无法继续调度")
                break
            done, _ = concurrent.futures.wait(
                running, return_when=concurrent.futures.FIRST_COMPLETED
            )
            for future in done:
                ident = running.pop(future)
                try:
                    completed[ident] = future.result()
                    print(f"[{completed[ident]['status']}] {ident}", flush=True)
                except Exception as error:
                    failed = f"{ident}: {error}"
                    for other in running:
                        other.cancel()
                    break
            if failed:
                break

    report = {
        "qbuild_version": VERSION,
        "manifest": str(resolve(args.manifest)),
        "jobs": jobs,
        "status": "FAILED" if failed else "PASS",
        "tasks": list(completed.values()),
        "failed": failed,
        "timestamp": int(time.time()),
    }
    REPORTS.mkdir(parents=True, exist_ok=True)
    report_path = REPORTS / f"engine-{int(time.time())}.json"
    atomic_json(report_path, report)
    if failed:
        print("BUILD FAILED:", failed, file=sys.stderr)
        return 1
    artifacts = [
        artifact for result in completed.values()
        for artifact in result.get("artifacts", [])
    ]
    atomic_json(ARTIFACTS, {
        "qbuild_version": VERSION,
        "artifacts": artifacts,
    })
    print(f"BUILD PASS: {len(completed)} tasks; report={report_path}")
    return 0


def verify(_args):
    if not ARTIFACTS.is_file():
        raise RuntimeError("尚无构建产物清单")
    manifest = load_json(ARTIFACTS)
    errors = []
    for item in manifest.get("artifacts", []):
        path = resolve(item["path"])
        if not path.is_file():
            errors.append("MISSING " + item["path"])
        elif digest_file(path) != item["sha256"]:
            errors.append("HASH-MISMATCH " + item["path"])
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print(f"ARTIFACT VERIFY PASS: {len(manifest.get('artifacts', []))} files")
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
    except (OSError, ValueError, KeyError, RuntimeError,
            subprocess.SubprocessError) as error:
        print("QBuild:", error, file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
