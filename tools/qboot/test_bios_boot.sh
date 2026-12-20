#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
cd "$ROOT_DIR"

IMAGE="build/qboot/qboot-bios.img"
EVIDENCE_DIR="${QBOOT_TEST_EVIDENCE_DIR:-build/test-evidence/qboot-bios}"
RUN_ID="${QBOOT_TEST_RUN_ID:-$(date +%Y%m%d-%H%M%S)-$$}"
SERIAL_LOG="$EVIDENCE_DIR/serial-$RUN_ID.log"
DEBUG_LOG="$EVIDENCE_DIR/debugcon-$RUN_ID.log"
TIMEOUT_SECONDS=20

fail() {
    echo "[QBOOT TEST FAIL] $*" >&2
    for log in "$DEBUG_LOG" "$SERIAL_LOG"; do
        if [ -f "$log" ]; then
            echo "===== $log =====" >&2
            cat "$log" >&2
        fi
    done
    exit 1
}

case "$RUN_ID" in
    ""|*[!A-Za-z0-9._-]*) fail "Invalid QBOOT_TEST_RUN_ID" ;;
esac
mkdir -p "$EVIDENCE_DIR" || fail "Cannot create evidence directory: $EVIDENCE_DIR"
[ ! -e "$SERIAL_LOG" ] && [ ! -e "$DEBUG_LOG" ] ||
    fail "Evidence path already exists; refusing to overwrite previous logs"

bash tools/qboot/prepare_fresh_artifacts.sh bios "$EVIDENCE_DIR/build-$RUN_ID.txt" || fail "Fresh BIOS build failed"
[ -s "$IMAGE" ] || fail "BIOS image not found"
command -v qemu-system-x86_64 >/dev/null 2>&1 ||
    fail "qemu-system-x86_64 not installed"
command -v timeout >/dev/null 2>&1 ||
    fail "timeout not installed"

echo "[QBOOT TEST] Booting from BIOS IDE disk..."

set +e
timeout --signal=TERM --kill-after=5s "${TIMEOUT_SECONDS}s" \
    qemu-system-x86_64 \
        -machine pc,accel=tcg \
        -cpu max \
        -m 256M \
        -drive "file=$IMAGE,format=raw,if=ide" \
        -boot c \
        -display none \
        -serial "file:$SERIAL_LOG" \
        -monitor none \
        -debugcon "file:$DEBUG_LOG" \
        -global isa-debugcon.iobase=0xe9 \
        -no-reboot \
        -no-shutdown

QEMU_STATUS=$?
set -e

if [ "$QEMU_STATUS" -ne 124 ]; then
    fail "Unexpected QEMU exit status: $QEMU_STATUS"
fi

require_marker() {
    local file="$1"
    local marker="$2"

    grep -Fq "$marker" "$file" ||
        fail "Missing marker: $marker"

    echo "[QBOOT TEST PASS] $marker"
}

require_marker "$DEBUG_LOG" "QBOOT_STAGE2_OK"
require_marker "$DEBUG_LOG" "QBOOT_E820_OK"
require_marker "$DEBUG_LOG" "QBOOT_KERNEL_LOADED"
require_marker "$DEBUG_LOG" "QBOOT_LONG_MODE_HANDOFF"

require_marker "$SERIAL_LOG" "Hello, x86_64 kernel!"
# QM_USERCOPY_R1_20261121
require_marker "$SERIAL_LOG" "[Usercopy] Recoverable supervisor page-fault copy fixup: PASS."
require_marker "$SERIAL_LOG" "Physical page allocator: initialized from Multiboot mmap."
require_marker "$SERIAL_LOG" "[Ring 3] Basic privilege transition: PASS."
require_marker "$SERIAL_LOG" "[Ring 3] User process tasks configured: PASS."
require_marker "$SERIAL_LOG" "[Ring 3] Private PML4 and USER/RW/NX stacks: ready."
require_marker "$SERIAL_LOG" "[Ring 3] Private CR3 activated. Entering CPL3."
require_marker "$SERIAL_LOG" "[Ring 3] Checked write syscall via user-copy: PASS."
require_marker "$SERIAL_LOG" "[Ring 3] PIT preemption from CPL3 with dedicated RSP0 stack: PASS."
require_marker "$SERIAL_LOG" "[Ring 3] ELF process exit and page reclamation: PASS."
require_marker "$SERIAL_LOG" "Scheduler initialized (2 kernel tasks, 8 user task slots, per-CPU idle contexts)."
require_marker "$SERIAL_LOG" "Starting unified preemptive task scheduler."
require_marker "$SERIAL_LOG" "[task A] running"
require_marker "$SERIAL_LOG" "[task B] running"

echo "[QBOOT TEST PASS] BIOS disk boot and kernel runtime verified."
echo "[QBOOT TEST] Runtime evidence retained: $EVIDENCE_DIR"
