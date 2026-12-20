#!/usr/bin/env bash
set -Eeuo pipefail

find_root() {
    local here="$1"
    while :; do
        if [[ -f "$here/Makefile" && -d "$here/arch/x86_64" && -d "$here/kernel" ]]; then
            printf '%s\n' "$here"
            return 0
        fi
        [[ "$here" == "/" ]] && return 1
        here="$(dirname -- "$here")"
    done
}

ROOT="$(find_root "$PWD" 2>/dev/null || true)"
if [[ -z "$ROOT" ]]; then
    SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)"
    ROOT="$(find_root "$SCRIPT_DIR" 2>/dev/null || true)"
fi
if [[ -z "$ROOT" ]]; then
    echo "[FAIL] Cannot find qmjyOS root (Makefile + arch/x86_64 + kernel required)." >&2
    exit 1
fi
cd "$ROOT"

STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
OUT="build/phase3-unified-closeout/source-export-$STAMP"
mkdir -p "$OUT/evidence/qboot-bios" "$OUT/evidence/qboot-uefi"

cat > "$OUT/manifest.txt" <<EOF
qmjyOS Phase 3 local source snapshot
Created UTC: $STAMP
Project root: $ROOT
HEAD: $(git rev-parse HEAD 2>/dev/null || echo unknown)
Branch: $(git branch --show-current 2>/dev/null || echo unknown)

This bundle intentionally excludes .git, build products, object files, ELF images,
and likely secret-bearing files. It includes source/config/docs/tests and current
tracked/untracked working-tree content so local-only R1/R2 changes are preserved.
EOF

if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    git status --short > "$OUT/git-status.txt"
    git diff --binary HEAD -- Makefile .github arch boot config docs drivers exec fs include init ipc kernel mm qboot sched security services tests tools > "$OUT/local-source-diff.patch" || true
else
    printf 'Not a Git worktree.\n' > "$OUT/git-status.txt"
    : > "$OUT/local-source-diff.patch"
fi

# Archive only source-bearing project paths. build/ is intentionally excluded.
PATHS=()
for p in Makefile README.md LICENSE .github arch boot config docs drivers exec fs include init ipc kernel linker32.ld linker64.ld mm qboot sched security services tests tools; do
    [[ -e "$p" ]] && PATHS+=("$p")
done
if [[ ${#PATHS[@]} -eq 0 ]]; then
    echo "[FAIL] No source paths found." >&2
    exit 1
fi

tar -czf "$OUT/project-source.tar.gz" \
    --exclude='.git' --exclude='build' --exclude='node_modules' \
    --exclude='__pycache__' --exclude='*.pyc' --exclude='*.o' \
    --exclude='*.d' --exclude='*.elf' --exclude='*.bin' \
    --exclude='*.img' --exclude='*.iso' --exclude='*.fd' \
    --exclude='.env' --exclude='*.pem' --exclude='*.key' \
    "${PATHS[@]}"

# Preserve the user's actual BIOS/UEFI serial evidence, if present.
for pair in \
    "build/test-evidence/qboot-bios:evidence/qboot-bios" \
    "build/test-evidence/qboot-uefi:evidence/qboot-uefi"; do
    src="${pair%%:*}"
    dst="$OUT/${pair#*:}"
    if [[ -d "$src" ]]; then
        find "$src" -maxdepth 1 -type f \( -name 'serial-*.log' -o -name 'debugcon-*.log' \) -exec cp -p {} "$dst/" \;
    fi
done

ARCHIVE="build/phase3-unified-closeout/qmjyOS-phase3-local-source-$STAMP.tar.gz"
mkdir -p "$(dirname -- "$ARCHIVE")"
tar -czf "$ARCHIVE" -C "$OUT" manifest.txt git-status.txt local-source-diff.patch project-source.tar.gz evidence

if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$ARCHIVE" | tee "$ARCHIVE.sha256"
elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$ARCHIVE" | tee "$ARCHIVE.sha256"
fi

printf '\n[PASS] Local source bundle created:\n%s\n' "$ROOT/$ARCHIVE"
printf '[INFO] Bundle size: '
du -h "$ARCHIVE" | awk '{print $1}'
printf '[INFO] Includes current local R1/R2 changes and available QBoot serial evidence.\n'
printf '[INFO] No source files were modified.\n'
