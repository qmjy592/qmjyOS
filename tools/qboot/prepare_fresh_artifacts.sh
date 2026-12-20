#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
cd "$ROOT_DIR"

MODE="${1:-}"
MANIFEST="${2:-}"

fail() {
    echo "[FRESH BUILD FAIL] $*" >&2
    exit 1
}

[ -n "$MANIFEST" ] || fail "Manifest path is required"

case "$MANIFEST" in
    /*) ;;
    *) MANIFEST="$ROOT_DIR/$MANIFEST" ;;
esac

LOG="${MANIFEST}.build.log"
mkdir -p "$(dirname "$MANIFEST")"

[ ! -e "$MANIFEST" ] || fail "Manifest already exists: $MANIFEST"
[ ! -e "$LOG" ] || fail "Build log already exists: $LOG"

case "$MODE" in
    bios)
        echo "[FRESH BUILD] Rebuilding BIOS kernel and image."
        {
            make --no-print-directory -B kernel64.bin
            bash tools/qboot/build_bios_image.sh
        } 2>&1 | tee "$LOG"
        ARTIFACTS=(
            kernel64.elf
            kernel64.bin
            build/qboot/qboot-bios.img
        )
        ;;
    uefi)
        echo "[FRESH BUILD] Rebuilding UEFI kernel, EFI application and ESP."
        make --no-print-directory -B qboot-uefi 2>&1 | tee "$LOG"
        ARTIFACTS=(
            kernel64-uefi.elf
            build/qboot-uefi/esp/EFI/BOOT/BOOTX64.EFI
            build/qboot-uefi/esp/EFI/QMJYOS/KERNEL64-UEFI.ELF
        )
        ;;
    qemu)
        echo "[FRESH BUILD] Rebuilding QEMU kernel and dependencies."
        make --no-print-directory -B kernel.elf 2>&1 | tee "$LOG"
        ARTIFACTS=(
            kernel.elf
            kernel64.elf
            kernel64.bin
        )
        ;;
    *)
        fail "Unknown build mode: $MODE"
        ;;
esac

for artifact in "${ARTIFACTS[@]}"; do
    [ -s "$artifact" ] || fail "Fresh artifact missing or empty: $artifact"
done

# Git metadata is optional: source handoff archives intentionally omit .git.
if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    GIT_HEAD="$(git rev-parse HEAD 2>/dev/null || printf '%s' UNKNOWN)"
    GIT_BRANCH="$(git branch --show-current 2>/dev/null || printf '%s' UNKNOWN)"
    GIT_STATUS="$(git status --short 2>/dev/null || printf '%s' UNAVAILABLE)"
else
    GIT_HEAD="NO_GIT_METADATA (source archive)"
    GIT_BRANCH="NO_GIT_METADATA"
    GIT_STATUS="(source archive; .git directory not included)"
fi

{
    echo "mode=$MODE"
    echo "timestamp=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "git_head=$GIT_HEAD"
    echo "git_branch=$GIT_BRANCH"
    echo "git_status_porcelain:"
    printf '%s\n' "$GIT_STATUS"
    echo
    echo "sha256:"
    sha256sum "${ARTIFACTS[@]}"
} > "$MANIFEST"

echo "[FRESH BUILD PASS] Mode: $MODE"
echo "[FRESH BUILD PASS] Manifest: $MANIFEST"
echo "[FRESH BUILD PASS] Build log: $LOG"
cat "$MANIFEST"
