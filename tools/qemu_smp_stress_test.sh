#!/usr/bin/env bash
# Stage 3 stress gate: long-running multi-core load with invariant checks.
#
#   tools/qemu_smp_stress_test.sh bios|uefi
#
# Builds a SMP_SCHED=1 SMP_STRESS=1 image, boots it under QEMU with -smp 2 and
# -smp 4 for QMJYOS_SMP_STRESS_TIMEOUT seconds each and then validates the serial
# log with tools/ci/check_smp_stress_log.py.  The run is only reported as PASS
# when the checker itself passes; a timeout, a panic, a stalled CPU, a lost
# wakeup or an interleaved log line all fail the step.
set -euo pipefail

ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$ROOT_DIR"

FIRMWARE="${1:-bios}"
RUN_ID="${QMJYOS_SMP_STRESS_RUN_ID:-$(date +%Y%m%d-%H%M%S)-$$}"
EVIDENCE_ROOT="${QMJYOS_SMP_STRESS_EVIDENCE_DIR:-build/test-evidence/qemu-smp-stress}"
MAKE_FLAGS="${QMJYOS_SMP_MAKE_FLAGS:-SMP_SCHED=1 SMP_STRESS=1}"
TIMEOUT_SECONDS="${QMJYOS_SMP_STRESS_TIMEOUT:-180}"

fail() {
    echo "[QEMU SMP STRESS FAIL] $*" >&2
    exit 1
}

case "$FIRMWARE" in
    bios|uefi) ;;
    *) fail "Usage: $0 bios|uefi" ;;
esac
case "$RUN_ID" in
    ""|*[!A-Za-z0-9._-]*) fail "Invalid run id" ;;
esac
command -v qemu-system-x86_64 >/dev/null 2>&1 ||
    fail "qemu-system-x86_64 is not installed"
command -v timeout >/dev/null 2>&1 || fail "timeout is not installed"
command -v python3 >/dev/null 2>&1 || fail "python3 is not installed"

if [ "$FIRMWARE" = bios ]; then
    echo "[QEMU SMP STRESS] Building BIOS kernel with $MAKE_FLAGS"
    # shellcheck disable=SC2086
    make -B kernel.elf ${MAKE_FLAGS} ${QMJYOS_MAKE_VARS:-} >/dev/null
    [ -s kernel.elf ] || fail "BIOS kernel image is missing"
else
    echo "[QEMU SMP STRESS] Building UEFI kernel and ESP with $MAKE_FLAGS"
    # shellcheck disable=SC2086
    make -B kernel64-uefi.elf ${MAKE_FLAGS} ${QMJYOS_MAKE_VARS:-} >/dev/null
    # shellcheck disable=SC2086
    make qboot-uefi ${MAKE_FLAGS} ${QMJYOS_MAKE_VARS:-} >/dev/null
    [ -s build/qboot-uefi/esp/EFI/QMJYOS/KERNEL64-UEFI.ELF ] ||
        fail "UEFI kernel is missing from the ESP"
fi

for cpus in 2 4; do
    evidence_dir="$EVIDENCE_ROOT/$FIRMWARE-$cpus"
    mkdir -p "$evidence_dir"
    log="$evidence_dir/serial-$RUN_ID.log"
    [ ! -e "$log" ] || fail "Refusing to overwrite evidence log: $log"

    if [ "$FIRMWARE" = bios ]; then
        qemu_args=(
            -machine pc,accel=tcg
            -cpu max
            -smp "$cpus"
            -m 256M
            -kernel kernel.elf
            -display none
            -serial "file:$log"
            -monitor none
            -no-reboot
            -no-shutdown
        )
    else
        esp="build/qboot-uefi/esp"
        OVMF_CODE="${OVMF_CODE:-/usr/share/OVMF/OVMF_CODE_4M.fd}"
        OVMF_VARS="${OVMF_VARS:-${OVMF_CODE/OVMF_CODE/OVMF_VARS}}"
        [ -s "$OVMF_CODE" ] || fail "OVMF code image not found: $OVMF_CODE"
        [ -s "$OVMF_VARS" ] || fail "OVMF vars image not found: $OVMF_VARS"
        vars_copy="$evidence_dir/OVMF_VARS-$RUN_ID.fd"
        [ ! -e "$vars_copy" ] || fail "Refusing to overwrite OVMF state: $vars_copy"
        cp "$OVMF_VARS" "$vars_copy"
        qemu_args=(
            -machine q35,accel=tcg
            -cpu max
            -smp "$cpus"
            -m 512M
            -drive "if=pflash,format=raw,readonly=on,file=$OVMF_CODE"
            -drive "if=pflash,format=raw,file=$vars_copy"
            -drive "format=raw,file=fat:rw:$PWD/$esp"
            -boot menu=on
            -net none
            -display none
            -monitor none
            -serial "file:$log"
            -no-reboot
            -no-shutdown
        )
    fi

    echo "[QEMU SMP STRESS] $FIRMWARE -smp $cpus for ${TIMEOUT_SECONDS}s"
    set +e
    timeout --signal=TERM --kill-after=10s "${TIMEOUT_SECONDS}s" \
        qemu-system-x86_64 "${qemu_args[@]}"
    qemu_status=$?
    set -e
    [ "$qemu_status" -eq 124 ] ||
        fail "QEMU exited unexpectedly with status $qemu_status (kernel died early)"

    lines="$(wc -l < "$log" || echo 0)"
    echo "[QEMU SMP STRESS] $FIRMWARE -smp $cpus: $lines serial lines in $log"

    if ! python3 tools/ci/check_smp_stress_log.py "$log" "$cpus" --min-reports 10; then
        fail "$FIRMWARE -smp $cpus log failed the invariant check: $log"
    fi
    echo "[QEMU SMP STRESS PASS] $FIRMWARE -smp $cpus; log: $log"
done

echo "[QEMU SMP STRESS PASS] multi-core stress, IPI storm, migration, block/wake and lock contention held for ${TIMEOUT_SECONDS}s per configuration."
echo "[QEMU SMP STRESS LIMIT] No AP hot-plug exists in this kernel, so the lifecycle tested is start-once-then-run-forever."
