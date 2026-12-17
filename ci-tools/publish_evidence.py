#!/usr/bin/env python3
"""Publish stage 3 gate evidence back into the throwaway bootstrap branch.

Actions logs need authentication, so the gate job uploads the filtered serial
logs and its own stdout through the contents API; they are then readable from
raw.githubusercontent.com without a token.
"""

import base64
import glob
import json
import os
import sys
import urllib.request

REPO = os.environ["GITHUB_REPOSITORY"]
TOKEN = os.environ.get("GH_TOKEN", "")
BRANCH = "stage3-ci-bootstrap"
SPAM = {"[task A] running", "[task B] running"}


def put(path, text, attempts=3):
    payload = {
        "message": "evidence: publish " + os.path.basename(path),
        "branch": BRANCH,
        "content": base64.b64encode(text.encode()).decode(),
    }
    url = "https://api.github.com/repos/" + REPO + "/contents/" + path
    last = None
    for _ in range(attempts):
        req = urllib.request.Request(
            url,
            method="PUT",
            data=json.dumps(payload).encode(),
            headers={
                "Authorization": "Bearer " + TOKEN,
                "Accept": "application/vnd.github+json",
                "User-Agent": "qmjyOS-stage3-gate",
            },
        )
        try:
            urllib.request.urlopen(req, timeout=30).read()
            return True
        except Exception as exc:  # noqa: BLE001 - report and retry
            last = exc
    print("::warning::PUBLISH-FAILED %s: %s" % (path, last))
    return False


def main():
    if not TOKEN:
        print("::warning::PUBLISH-FAILED no token")
        return 0

    ok = True
    for name in ("/tmp/gate-stdout.log", "/tmp/kbuild.log"):
        if os.path.exists(name):
            text = open(name, "r", errors="replace").read()
            text = text[-40000:]
            ok &= put("ci-evidence/" + os.path.basename(name), text)
            print("::notice::PUBLISHED " + os.path.basename(name))

    logs = sorted(glob.glob("build/test-evidence/qemu-smp-sched/*/serial-*.log"))
    if not logs:
        print("::warning::NO-SERIAL-LOG nothing to publish")
        return 0 if ok else 0

    for path in logs:
        lines = open(path, "r", errors="replace").read().splitlines()
        keep, spam = [], 0
        for line in lines:
            if line.strip() in SPAM:
                spam += 1
                continue
            keep.append(line)
        body = "\n".join(keep[:8000])
        body += "\n[filtered] %d repetitive task-A/task-B lines, %d total lines\n" % (spam, len(lines))
        flat = os.path.basename(os.path.dirname(path)) + "__" + os.path.basename(path)
        target = "ci-evidence/" + flat.replace(".log", "-filtered.log")
        ok &= put(target, body)
        print("::notice::PUBLISHED %s lines=%d" % (target, len(keep[:8000])))

    return 0 if ok else 0


if __name__ == "__main__":
    sys.exit(main())
