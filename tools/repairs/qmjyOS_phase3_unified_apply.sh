#!/data/data/com.termux/files/usr/bin/bash
set -Eeuo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
PATCH="${1:-$HOME/storage/downloads/qmjyOS_phase3_unified_repair_20261122.patch}"
EXPECTED_SHA256="6c54542938254902cfd3c7e93ec87224dd468c9be3ba67f014cbbece3cd49244"

cd "$ROOT"

fail() {
    printf '\n[STOP] %s\n' "$1" >&2
    exit 1
}

[ -f Makefile ] || fail "未找到项目 Makefile"
[ -f "$PATCH" ] || fail "未找到下载的修复补丁"
command -v git >/dev/null 2>&1 || fail "缺少 git"
command -v sha256sum >/dev/null 2>&1 || fail "缺少 sha256sum"

ACTUAL_SHA256="$(sha256sum "$PATCH" | awk '{print $1}')"
[ "$ACTUAL_SHA256" = "$EXPECTED_SHA256" ] || fail "补丁 SHA-256 不匹配"

git rev-parse --show-toplevel >/dev/null 2>&1 || fail "当前目录不是 Git 工作区"

echo "===== Phase 3 unified repair ====="
echo "Repository: $ROOT"
echo "Patch: $PATCH"
echo "SHA-256: $ACTUAL_SHA256"

# 先检查全部补丁块，不通过则不修改源码。
git apply --check "$PATCH" || fail "源码版本不匹配，没有应用补丁"

STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
BACKUP="$ROOT/build/phase3-unified-closeout/backups/unified-apply-$STAMP"

mkdir -p "$BACKUP/files"
cp -p "$PATCH" "$BACKUP/repair.patch"
: > "$BACKUP/files.list"

while IFS=$'\t' read -r added removed rel; do
    [ -n "$rel" ] || continue

    case "$rel" in
        /*|..|../*|*/../*|*/..) fail "补丁路径越界：$rel" ;;
    esac

    printf '%s\n' "$rel" >> "$BACKUP/files.list"

    if [ -f "$ROOT/$rel" ]; then
        mkdir -p "$BACKUP/files/$(dirname "$rel")"
        cp -p "$ROOT/$rel" "$BACKUP/files/$rel"
    fi
done < <(git apply --numstat "$PATCH")

echo "[BACKUP] $BACKUP"
echo "[PATCH] applying $(wc -l < "$BACKUP/files.list" | tr -d ' ') files"

git apply "$PATCH"

echo "===== Whitespace check ====="
git diff --check || fail "git diff --check 未通过，请检查修改"

echo
echo "[PASS] Phase 3 unified patch applied"
echo "Backup: $BACKUP"
echo "No commit or push performed."
