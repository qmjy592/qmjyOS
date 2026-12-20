#!/usr/bin/env python3
"""Unit and regression tests for the QBuild 2.0.0 DAG engine."""
from __future__ import annotations
import json
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/qbuild"))
import build_engine as engine


class BuildEngineTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        (self.root / "input.txt").write_text("alpha\n", encoding="utf-8")
        self.state = self.root / "build/qbuild/engine"
        self.cache = self.state / "cache"
        self.artifacts = self.state / "artifacts.json"
        self.reports = self.root / "build/qbuild/reports"
        self.patches = [
            patch.object(engine, "ROOT", self.root),
            patch.object(engine, "STATE", self.state),
            patch.object(engine, "CACHE", self.cache),
            patch.object(engine, "ARTIFACTS", self.artifacts),
            patch.object(engine, "REPORTS", self.reports),
        ]
        for item in self.patches:
            item.start()

    def tearDown(self):
        for item in reversed(self.patches):
            item.stop()
        self.temp.cleanup()

    def task(self, ident="write-output", output="out.txt", deps=None):
        code = ("from pathlib import Path; value=Path('input.txt').read_text(); "
                f"Path({output!r}).write_text(value)")
        return {"id": ident, "command": [sys.executable, "-c", code],
                "inputs": ["input.txt"], "outputs": [output], "deps": deps or [], "cwd": "."}

    def run_build(self, tasks, jobs=2, force=False):
        manifest = self.root / "tasks.json"
        manifest.write_text(json.dumps({"schema_version": 2, "tasks": tasks}), encoding="utf-8")
        return engine.build(SimpleNamespace(manifest=str(manifest), jobs=jobs, force=force))

    def test_duplicate_ids_rejected(self):
        with self.assertRaisesRegex(ValueError, "重复任务 id"):
            engine.validate_tasks([self.task(), self.task()])

    def test_unknown_dependency_rejected(self):
        task = self.task()
        task["deps"] = ["missing"]
        with self.assertRaisesRegex(ValueError, "未知依赖"):
            engine.validate_tasks([task])

    def test_dependency_cycle_rejected(self):
        first, second = self.task("first", "first.out"), self.task("second", "second.out")
        first["deps"], second["deps"] = ["second"], ["first"]
        with self.assertRaisesRegex(ValueError, "循环"):
            engine.validate_tasks([first, second])

    def test_duplicate_output_owner_rejected(self):
        with self.assertRaisesRegex(ValueError, "产物重复归属"):
            engine.validate_tasks([self.task("one"), self.task("two")])

    def test_invalid_jobs_rejected(self):
        with self.assertRaisesRegex(ValueError, "--jobs"):
            self.run_build([self.task()], jobs=0)

    def test_cache_invalidation_and_force(self):
        self.assertEqual(self.run_build([self.task()]), 0)
        self.assertEqual(self.run_build([self.task()]), 0)
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        self.assertEqual(json.loads(report.read_text())["tasks"][0]["status"], "CACHED")
        (self.root / "input.txt").write_text("beta\n", encoding="utf-8")
        self.assertEqual(self.run_build([self.task()]), 0)
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        self.assertEqual(json.loads(report.read_text())["tasks"][0]["status"], "BUILT")
        self.assertEqual((self.root / "out.txt").read_text(), "beta\n")
        self.assertEqual(self.run_build([self.task()], force=True), 0)
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        self.assertEqual(json.loads(report.read_text())["tasks"][0]["status"], "BUILT")

    def test_dependency_output_change_invalidates_downstream_cache(self):
        first = {
            "id": "compile",
            "command": [sys.executable, "-c", "from pathlib import Path; Path('object.bin').write_text(Path('input.txt').read_text())"],
            "inputs": ["input.txt"], "outputs": ["object.bin"],
        }
        second = {
            "id": "link",
            "command": [sys.executable, "-c", "from pathlib import Path; Path('kernel.bin').write_text(Path('object.bin').read_text() + '!')"],
            "outputs": ["kernel.bin"], "deps": ["compile"],
        }
        self.assertEqual(self.run_build([first, second]), 0)
        self.assertEqual(self.run_build([first, second]), 0)
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        statuses = {item["id"]: item["status"] for item in json.loads(report.read_text())["tasks"]}
        self.assertEqual(statuses, {"compile": "CACHED", "link": "CACHED"})
        (self.root / "input.txt").write_text("changed", encoding="utf-8")
        self.assertEqual(self.run_build([first, second]), 0)
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        statuses = {item["id"]: item["status"] for item in json.loads(report.read_text())["tasks"]}
        self.assertEqual(statuses, {"compile": "BUILT", "link": "BUILT"})
        self.assertEqual((self.root / "kernel.bin").read_text(), "changed!")

    def test_environment_change_invalidates_task_cache(self):
        task = self.task()
        task["environment"] = {"BUILD_MODE": "normal"}
        self.assertEqual(self.run_build([task]), 0)
        self.assertEqual(self.run_build([task]), 0)
        task["environment"]["BUILD_MODE"] = "diagnostic"
        self.assertEqual(self.run_build([task]), 0)
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        self.assertEqual(json.loads(report.read_text())["tasks"][0]["status"], "BUILT")

    def test_dag_dependency_order(self):
        first = {"id": "first",
                 "command": [sys.executable, "-c", "from pathlib import Path; Path('first.txt').write_text('ready')"],
                 "outputs": ["first.txt"]}
        second = {"id": "second",
                  "command": [sys.executable, "-c", "from pathlib import Path; assert Path('first.txt').read_text() == 'ready'; Path('second.txt').write_text('done')"],
                  "outputs": ["second.txt"], "deps": ["first"]}
        self.assertEqual(self.run_build([second, first], jobs=2), 0)
        self.assertEqual((self.root / "second.txt").read_text(), "done")

    def test_failed_build_invalidates_previous_artifact_manifest(self):
        self.assertEqual(self.run_build([self.task()]), 0)
        bad = {"id": "failure", "command": [sys.executable, "-c", "raise SystemExit(9)"],
               "outputs": ["never-created.bin"]}
        self.assertEqual(self.run_build([bad]), 1)
        with self.assertRaisesRegex(RuntimeError, "最近一次构建未通过"):
            engine.verify()

    def test_tampered_cached_output_is_rebuilt(self):
        self.assertEqual(self.run_build([self.task()]), 0)
        (self.root / "out.txt").write_text("broken", encoding="utf-8")
        self.assertEqual(self.run_build([self.task()]), 0)
        self.assertEqual((self.root / "out.txt").read_text(), "alpha\n")
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        self.assertEqual(json.loads(report.read_text())["tasks"][0]["status"], "BUILT")

    def test_verify_detects_modified_artifact(self):
        self.assertEqual(self.run_build([self.task()]), 0)
        (self.root / "out.txt").write_text("tampered\n", encoding="utf-8")
        self.assertEqual(engine.verify(), 1)

    def test_depfile_continuation_and_escaped_spaces(self):
        dep = self.root / "sample.d"
        (self.root / "header with space.h").write_text("header", encoding="utf-8")
        dep.write_text("out.o: input.c \\\n header\\ with\\ space.h\nheader\\ with\\ space.h:\n", encoding="utf-8")
        values = engine.depfile_inputs(dep, self.root)
        self.assertIn((self.root / "header with space.h").resolve(), values)

    def test_depfile_header_change_invalidates_task_cache(self):
        (self.root / "header.h").write_text("one", encoding="utf-8")
        code = (
            "from pathlib import Path; "
            "Path('out.txt').write_text(Path('input.txt').read_text() + Path('header.h').read_text()); "
            "Path('out.d').write_text('out.txt: input.txt header.h\\n')"
        )
        task = {
            "id": "header-dependent",
            "command": [sys.executable, "-c", code],
            "inputs": ["input.txt"], "depfile": "out.d", "outputs": ["out.txt"],
        }
        self.assertEqual(self.run_build([task]), 0)
        self.assertEqual(self.run_build([task]), 0)
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        self.assertEqual(json.loads(report.read_text())["tasks"][0]["status"], "CACHED")
        (self.root / "header.h").write_text("two", encoding="utf-8")
        self.assertEqual(self.run_build([task]), 0)
        report = max(self.reports.glob("engine-*.json"), key=lambda p: p.name)
        self.assertEqual(json.loads(report.read_text())["tasks"][0]["status"], "BUILT")
        self.assertEqual((self.root / "out.txt").read_text(), "alpha\ntwo")

    def test_empty_output_rejected(self):
        task = {"id": "empty",
                "command": [sys.executable, "-c", "from pathlib import Path; Path('empty.bin').touch()"],
                "outputs": ["empty.bin"]}
        self.assertEqual(self.run_build([task]), 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
