#!/usr/bin/env python3
"""Regression tests for firmware-aware QBuild module plans."""
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PLANNER = ROOT / "tools/qbuild/module_plan.py"


def run_plan(boot):
    return subprocess.run(
        [sys.executable, str(PLANNER), "--boot", boot, "--show"],
        cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        check=False,
    )


class FirmwarePlanTests(unittest.TestCase):
    def test_bios_plan_contains_only_bios_boot_module(self):
        result = run_plan("bios")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("启动目标：x86_64 + BIOS", result.stdout)
        self.assertIn("QBOOT_BIOS", result.stdout)
        self.assertNotIn("QBOOT_UEFI", result.stdout)
        self.assertIn("UEFI 源码：0", result.stdout)

    def test_uefi_plan_activates_optional_uefi_loader(self):
        result = run_plan("uefi")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("启动目标：x86_64 + UEFI", result.stdout)
        self.assertIn("QBOOT_UEFI", result.stdout)
        self.assertNotIn("QBOOT_BIOS", result.stdout)
        self.assertIn("UEFI 源码：2", result.stdout)

    def test_bios_plan_rejects_explicit_uefi_module(self):
        result = subprocess.run(
            [sys.executable, str(PLANNER), "--boot", "bios",
             "--module", "QBOOT_UEFI", "--show"],
            cwd=ROOT, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, check=False,
        )
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("不能参与 BIOS", result.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
