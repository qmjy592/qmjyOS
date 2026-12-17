#!/usr/bin/env bash
# Verify that an OPEN DRAFT pull request exists for the feature branch.
#
# The gate used to print "Open the draft pull request once: success" even when
# gh pr create failed (repository setting "Allow GitHub Actions to create and
# approve pull requests" is off), because the failure was only turned into an
# annotation.  This check asks the API instead of trusting a workflow step, and
# its exit status is what the SUMMARY records.
#
# Exit codes: 0 PASS, 1 FAIL, 3 UNKNOWN.  An anonymous API call from a CI runner
# is rate limited often enough that turning 403/429 into "the PR is not a draft"
# would be a lie in the other direction: an unanswerable query is UNKNOWN, never
# PASS and never FAIL.
set -uo pipefail

BRANCH="${1:-${BRANCH:-stage3-smp-sched-2026-12-17}}"
REPO="${GITHUB_REPOSITORY:-qmjy592/qmjyOS}"
OWNER="${REPO%%/*}"
API="https://api.github.com/repos/$REPO/pulls?head=${OWNER}:${BRANCH}&state=open&per_page=10"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DECIDE="$SCRIPT_DIR/pr_state.py"

if ! command -v curl >/dev/null 2>&1; then
    echo "[PR CHECK UNKNOWN] curl is not available"
    exit 3
fi
if [ ! -f "$DECIDE" ]; then
    echo "[PR CHECK UNKNOWN] missing $DECIDE"
    exit 3
fi

attempt=1
max_attempts=4
status=000
while [ "$attempt" -le "$max_attempts" ]; do
    if [ -n "${GITHUB_TOKEN:-}" ]; then
        body="$(curl -sS --max-time 20 -w '\n%{http_code}' \
            -H "Authorization: Bearer ${GITHUB_TOKEN}" \
            -H "Accept: application/vnd.github+json" "$API")"
    else
        body="$(curl -sS --max-time 20 -w '\n%{http_code}' \
            -H "Accept: application/vnd.github+json" "$API")"
    fi
    rc=$?
    if [ "$rc" -ne 0 ]; then
        body=$'\n000'
    fi
    status="$(printf '%s' "$body" | tail -n 1)"
    body="$(printf '%s' "$body" | sed '$d')"
    case "$status" in
        200) break ;;
        403|429|000|5??)
            echo "[PR CHECK RETRY] attempt $attempt/$max_attempts: HTTP $status"
            if [ "$attempt" -lt "$max_attempts" ]; then
                sleep $((attempt * attempt * 2))
            fi
            ;;
        *)
            echo "[PR CHECK FAIL] GitHub API returned HTTP $status"
            exit 1
            ;;
    esac
    attempt=$((attempt + 1))
done

if [ "$status" != "200" ]; then
    echo "[PR CHECK UNKNOWN] GitHub API still unreachable after $max_attempts attempts (last HTTP $status)"
    exit 3
fi

printf '%s' "$body" | QM_PR_BRANCH="$BRANCH" python3 "$DECIDE"
exit $?
