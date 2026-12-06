#!/usr/bin/env bash
set -Eeuo pipefail

EXPECTED_SHA256="49d04db9a44276e9a1f73dcb71398e2a019d7b06a2ad4eee0ec411277db91ba1"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(git -C "$SCRIPT_DIR" rev-parse --show-toplevel 2>/dev/null || git rev-parse --show-toplevel)"
PATCH="${1:-$ROOT/build/phase3-unified-closeout/batch3/qmjyOS_phase3_unified_repair_batch3_20261123.patch}"

export GIT_PAGER=cat PAGER=cat
fail() { printf '\n[STOP] %s\n' "$1" >&2; exit 1; }

cd "$ROOT"
[ -f Makefile ] || fail "qmjyOS repository root not found"
[ -s "$PATCH" ] || fail "Batch 3 patch file not found: $PATCH"
command -v git >/dev/null 2>&1 || fail "git is required"
command -v sha256sum >/dev/null 2>&1 || fail "sha256sum is required"

ACTUAL_SHA256="$(sha256sum "$PATCH" | awk '{print $1}')"
[ "$ACTUAL_SHA256" = "$EXPECTED_SHA256" ] || fail "Patch SHA-256 mismatch"

printf '%s\n' "===== qmjyOS Phase 3 Batch 3 ====="
printf 'Repository: %s\nPatch: %s\n' "$ROOT" "$PATCH"
printf '[SHA256] %s\n' "$ACTUAL_SHA256"

git apply --check "$PATCH" || fail "Patch does not match the current Batch 2 baseline; no files changed"

STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
BACKUP="$ROOT/build/phase3-unified-closeout/backups/batch3-$STAMP"
mkdir -p "$BACKUP/files"
git apply --numstat "$PATCH" > "$BACKUP/numstat"
: > "$BACKUP/manifest"

while IFS=$'\t' read -r added removed rel; do
    [ -n "$rel" ] || continue
    case "$rel" in
        /*|..|../*|*/../*|*/..) fail "Unsafe patch path: $rel" ;;
    esac
    if [ -e "$ROOT/$rel" ] || [ -L "$ROOT/$rel" ]; then
        printf 'EXIST\t%s\n' "$rel" >> "$BACKUP/manifest"
        mkdir -p "$BACKUP/files/$(dirname "$rel")"
        cp -p "$ROOT/$rel" "$BACKUP/files/$rel"
    else
        printf 'NEW\t%s\n' "$rel" >> "$BACKUP/manifest"
    fi
done < "$BACKUP/numstat"

printf '[BACKUP] %s\n' "$BACKUP"
printf '[PATCH] applying %s files\n' "$(wc -l < "$BACKUP/manifest" | tr -d ' ')"

if ! git apply "$PATCH"; then
    fail "git apply failed; inspect repository before retrying"
fi

if ! git --no-pager -c core.pager=cat diff --check; then
    echo '[ROLLBACK] restoring pre-apply files' >&2
    while IFS=$'\t' read -r kind rel; do
        [ -n "$rel" ] || continue
        if [ "$kind" = EXIST ]; then
            mkdir -p "$ROOT/$(dirname "$rel")"
            cp -p "$BACKUP/files/$rel" "$ROOT/$rel"
        else
            rm -f "$ROOT/$rel"
        fi
    done < "$BACKUP/manifest"
    fail "Batch 3 changes rolled back"
fi

printf '\n[PASS] Batch 3 applied and git diff --check passed\n'
printf '[BACKUP] %s\n' "$BACKUP"
printf '%s\n' 'No commit or push performed.'
