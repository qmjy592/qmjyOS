#!/usr/bin/env bash
set -Eeuo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)"
cd "$ROOT"

mkdir -p build/ci-pycache

echo "===== CI: maintained shell and Python syntax ====="
python3 - <<'PYCODE'
from __future__ import annotations

import pathlib
import py_compile
import subprocess
import sys

ROOT = pathlib.Path.cwd().resolve()
EXCLUDED_PARTS = {".git", "build", "__pycache__", ".venv", "venv"}
ARCHIVE_PREFIXES = (
    "docs/history/legacy-tools/",
    "docs/development/repair-history/",
)


def excluded(path: pathlib.Path) -> bool:
    rel = path.relative_to(ROOT).as_posix()
    return any(part in EXCLUDED_PARTS for part in path.relative_to(ROOT).parts) or rel.startswith(ARCHIVE_PREFIXES)


def git_paths(pathspecs: list[str]) -> list[pathlib.Path] | None:
    try:
        probe = subprocess.run(
            ["git", "rev-parse", "--show-toplevel"], cwd=ROOT,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
        )
        if probe.returncode != 0:
            return None
        result = subprocess.run(
            ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", *pathspecs],
            cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        )
        if result.returncode != 0:
            return None
        return [ROOT / pathlib.Path(item.decode()) for item in result.stdout.split(b"\0") if item]
    except OSError:
        return None


def discover(patterns: tuple[str, ...], git_specs: list[str]) -> list[pathlib.Path]:
    found = git_paths(git_specs)
    if found is None:
        found = [item for pattern in patterns for item in ROOT.rglob(pattern)]
    unique = {item.resolve() for item in found if item.is_file() and not excluded(item.resolve())}
    return sorted(unique, key=lambda item: item.relative_to(ROOT).as_posix())


shell_files = discover(("*.sh",), ["*.sh", "tools/qbuild/qbuild"])
qbuild_cli = ROOT / "tools/qbuild/qbuild"
if qbuild_cli.is_file() and qbuild_cli.resolve() not in shell_files:
    shell_files.append(qbuild_cli.resolve())
shell_files = sorted(set(shell_files))
python_files = discover(("*.py",), ["*.py"])

errors: list[str] = []
for path in shell_files:
    rel = path.relative_to(ROOT)
    first = path.read_text(encoding="utf-8", errors="replace").splitlines()[:1]
    shebang = first[0] if first else ""
    shell = "sh" if shebang in ("#!/bin/sh", "#!/usr/bin/env sh") or shebang.endswith("/sh") else "bash"
    print(f"[{shell.upper()}] {rel}")
    result = subprocess.run([shell, "-n", str(path)], text=True, capture_output=True)
    if result.returncode or result.stderr.strip():
        errors.append(f"[FAIL] {rel}: syntax check failed\n{result.stderr}{result.stdout}")

for path in python_files:
    rel = path.relative_to(ROOT)
    print(f"[PYTHON] {rel}")
    cache_name = rel.as_posix().replace("/", "__") + ".pyc"
    try:
        py_compile.compile(
            str(path), doraise=True,
            cfile=str(ROOT / "build/ci-pycache" / cache_name),
        )
    except py_compile.PyCompileError as exc:
        errors.append(str(exc))

if errors:
    print("\n".join(errors), file=sys.stderr)
    raise SystemExit(1)
print(f"[PASS] Maintained shell syntax: {len(shell_files)} files")
print(f"[PASS] Maintained Python syntax: {len(python_files)} files")
PYCODE

sh -n tools/qbuild/qbuild
echo "[CI PASS] Maintained shell and Python syntax checks passed."
