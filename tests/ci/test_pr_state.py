#!/usr/bin/env python3
"""The draft-PR gate must distinguish "wrong" from "could not ask"."""
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCRIPT = os.path.join(ROOT, "tools", "ci", "pr_state.py")
BRANCH = "stage3-smp-sched-2026-12-17"

RATE_LIMIT = {
    "message": "API rate limit exceeded for 3.42.157.110.",
    "documentation_url": "https://docs.github.com/rest/overview/resources-in-the-rest-api#rate-limiting",
}

OPEN_DRAFT = [{
    "number": 1,
    "draft": True,
    "html_url": "https://github.com/qmjy592/qmjyOS/pull/1",
    "base": {"ref": "main"},
    "head": {"ref": BRANCH},
}]


def run(payload):
    raw = payload if isinstance(payload, str) else json.dumps(payload)
    proc = subprocess.run([sys.executable, SCRIPT], input=raw, text=True,
                          capture_output=True,
                          env=dict(os.environ, QM_PR_BRANCH=BRANCH))
    return proc.returncode, proc.stdout


def main():
    rc, out = run(OPEN_DRAFT)
    assert rc == 0, out
    assert "[PR CHECK PASS]" in out, out

    rc, out = run(RATE_LIMIT)
    assert rc == 3, (rc, out)
    assert "[PR CHECK UNKNOWN]" in out, out
    assert "PASS" not in out, out

    rc, out = run([])
    assert rc == 1 and "[PR CHECK FAIL]" in out, out

    rc, out = run(dict(OPEN_DRAFT[0], draft=False))
    rc, out = run([dict(OPEN_DRAFT[0], draft=False)])
    assert rc == 1 and "not a draft" in out, out

    rc, out = run([dict(OPEN_DRAFT[0], base={"ref": "release"})])
    assert rc == 1 and "expected main" in out, out

    rc, out = run("not json at all")
    assert rc == 3 and "[PR CHECK UNKNOWN]" in out, out

    print("draft-PR checker states (PASS/FAIL/UNKNOWN): PASS")


if __name__ == "__main__":
    main()
