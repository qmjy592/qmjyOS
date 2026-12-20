#!/usr/bin/env python3
"""Decide the state of the draft PR from a GitHub API response.

Exit codes are the contract with the gate wrapper:

    0  PASS     an open draft PR for the branch targets main
    1  FAIL     the API answered, and the answer is wrong (no PR, not draft,
                wrong base)
    3  UNKNOWN  the API could not be asked (rate limit, network, auth); the
                gate must record UNKNOWN, never PASS and never FAIL

Splitting the decision out of the shell makes it testable with captured API
payloads, which is how the "rate limit is not a PR state" rule is kept honest.
"""

import json
import os
import sys

PASS = 0
FAIL = 1
UNKNOWN = 3


def decide(raw, branch):
    try:
        payload = json.loads(raw)
    except json.JSONDecodeError:
        print("[PR CHECK UNKNOWN] the API response is not JSON: %r" % raw[:120])
        return UNKNOWN
    if isinstance(payload, dict):
        message = str(payload.get("message", payload))
        if payload.get("documentation_url") or "rate limit" in message.lower():
            print("[PR CHECK UNKNOWN] GitHub API refused the query: %s" % message)
            return UNKNOWN
        print("[PR CHECK UNKNOWN] unexpected API object: %s" % message)
        return UNKNOWN
    if not isinstance(payload, list):
        print("[PR CHECK UNKNOWN] unexpected API payload type: %s"
              % type(payload).__name__)
        return UNKNOWN
    matches = [p for p in payload if p.get("head", {}).get("ref") == branch]
    if not matches:
        print("[PR CHECK FAIL] no OPEN pull request from %s "
              "(the branch exists, the draft PR does not)" % branch)
        return FAIL
    default_branch = os.environ.get("QM_PR_BASE", "main")
    for pull in matches:
        print("[PR CHECK] number=%s draft=%s base=%s url=%s"
              % (pull["number"], pull.get("draft"), pull["base"]["ref"],
                 pull["html_url"]))
        if pull["base"]["ref"] != default_branch:
            print("[PR CHECK FAIL] PR base is %s, expected %s"
                  % (pull["base"]["ref"], default_branch))
            return FAIL
        if not pull.get("draft"):
            print("[PR CHECK FAIL] PR #%s is open but not a draft" % pull["number"])

            return FAIL
    print("[PR CHECK PASS] draft PR #%s is open against %s"
          % (matches[0]["number"], default_branch))
    return PASS


def main():
    branch = os.environ.get("QM_PR_BRANCH", "stage3-smp-sched-2026-12-17")
    raw = sys.stdin.read()
    return decide(raw, branch)


if __name__ == "__main__":
    sys.exit(main())
