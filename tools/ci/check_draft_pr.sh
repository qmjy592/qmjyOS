#!/usr/bin/env bash
# Verify that an OPEN DRAFT pull request exists for the feature branch.
#
# The gate used to print "Open the draft pull request once: success" even when
# gh pr create failed (repository setting "Allow GitHub Actions to create and
# approve pull requests" is off), because the failure was only turned into an
# annotation.  This check asks the API instead of trusting a workflow step, and
# its exit status is what the SUMMARY records.
set -euo pipefail

BRANCH="${1:-${BRANCH:-stage3-smp-sched-2026-12-17}}"
REPO="${GITHUB_REPOSITORY:-qmjy592/qmjyOS}"
OWNER="${REPO%%/*}"
API="https://api.github.com/repos/$REPO/pulls?head=${OWNER}:${BRANCH}&state=open&per_page=10"

if ! command -v curl >/dev/null 2>&1; then
    echo "[PR CHECK FAIL] curl is not available"
    exit 1
fi

if [ -n "${GITHUB_TOKEN:-}" ]; then
    response="$(curl -sS -H "Authorization: Bearer ${GITHUB_TOKEN}" \
        -H "Accept: application/vnd.github+json" "$API")"
else
    response="$(curl -sS -H "Accept: application/vnd.github+json" "$API")"
fi

export QM_PR_RESPONSE="$response"
export QM_PR_BRANCH="$BRANCH"

python3 - <<'PY'
import json
import os
import sys

branch = os.environ["QM_PR_BRANCH"]
raw = os.environ.get("QM_PR_RESPONSE", "")
try:
    pulls = json.loads(raw)
except json.JSONDecodeError:
    print("[PR CHECK FAIL] cannot parse the GitHub API response: %r" % raw[:200])
    sys.exit(1)
if isinstance(pulls, dict):
    print("[PR CHECK FAIL] GitHub API error: %s" % pulls.get("message", pulls))
    sys.exit(1)
matches = [p for p in pulls if p.get("head", {}).get("ref") == branch]
if not matches:
    print("[PR CHECK FAIL] no OPEN pull request from %s "
          "(the branch exists, the draft PR does not)" % branch)
    sys.exit(1)
pull = matches[0]
print("[PR CHECK] number=%s draft=%s base=%s url=%s"
      % (pull["number"], pull.get("draft"), pull["base"]["ref"], pull["html_url"]))
if pull["base"]["ref"] != "main":
    print("[PR CHECK FAIL] PR base is %s, expected main" % pull["base"]["ref"])
    sys.exit(1)
if not pull.get("draft"):
    print("[PR CHECK FAIL] PR #%s is open but not a draft" % pull["number"])
    sys.exit(1)
print("[PR CHECK PASS] draft PR #%s is open against main" % pull["number"])
PY
