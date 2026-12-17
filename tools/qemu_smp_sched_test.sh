#!/usr/bin/env bash
# Stage 3 gate: build the kernel with AP scheduling enabled and prove that
# application processors actually execute scheduler tasks under QEMU.
#
#   tools/qemu_smp_sched_test.sh bios|uefi
#
# Both firmware paths build the image they test (SMP_SCHED=1 plus whatever is
# in QMJYOS_SMP_MAKE_FLAGS), so a run can never borrow a stale kernel.
set -euo pipefail

ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$ROOT_DIR"

FIRMWARE="${1:-bios}"
RUN_ID="${QMJYOS_SMP_SCHED_RUN_ID:-$(date +%Y%m%d-%H%M%S)-$$}"
EVIDENCE_ROOT="${QMJYOS_SMP_SCHED_EVIDENCE_DIR:-build/test-evidence/qemu-smp-sched}"
MAKE_FLAGS="${QMJYOS_SMP_MAKE_FLAGS:-SMP_SCHED=1}"

fail() {
    echo "[QEMU SMP SCHED FAIL] $*" >&2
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

if [ "$FIRMWARE" = bios ]; then
    TIMEOUT_SECONDS="${QMJYOS_SMP_SCHED_TIMEOUT:-60}"
else
    # OVMF + TCG + 4 cores needs more wall clock than the multiboot path.
    TIMEOUT_SECONDS="${QMJYOS_SMP_SCHED_TIMEOUT:-120}"
fi

hex32() {
    printf '0x%08x' "$1"
}

verify_log() {
    log="$1"
    cpus="$2"
    expected_aps=$((cpus - 1))
    ap_hex="$(hex32 "$expected_aps")"
    cpu_hex_all="$(hex32 "$cpus")"

    grep -Fq "Scheduler initialized" "$log" ||
        fail "scheduler banner missing in $log"
    if grep -Eq 'KERNEL PANIC|Exception:' "$log"; then
        fail "kernel reported a fault in $log"
    fi
    if grep -Fq "[SMP-SCHED] no application processor is online" "$log"; then
        fail "no AP was visible to the scheduler in $log"
    fi

    # Platform plumbing that SMP bring-up depends on, asserted for both
    # firmwares: ACPI RSDP -> MADT -> BSP LAPIC -> GDT/TSS for the APs.
    grep -Fq "[SMP] MADT parsed" "$log" ||
        fail "ACPI MADT was not parsed in $log"
    grep -Fq "[SMP] BSP LAPIC initialized." "$log" ||
        fail "BSP LAPIC was not initialized in $log"
    grep -Fq "GDT and TSS initialized." "$log" ||
        fail "GDT/TSS initialization marker missing in $log"

    # The scheduler must see exactly the CPUs QEMU was given; this is the
    # regression check for qm_sched_cpu_init_all() wiping AP online state.
    grep -Fq "[SMP] Scheduler-visible online CPUs: $cpu_hex_all" "$log" ||
        fail "scheduler does not see $cpus CPUs (expected marker '$cpu_hex_all') in $log"

    grep -Fq "[SMP-SCHED] queued " "$log" ||
        fail "self-test tasks were never queued in $log"
    grep -Fq " across $ap_hex APs." "$log" ||
        fail "self-test did not queue tasks on $expected_aps APs in $log"

    cpu=1
    while [ "$cpu" -lt "$cpus" ]; do
        cpu_hex="$(hex32 "$cpu")"
        grep -Fq "AP scheduler running on cpu=$cpu_hex" "$log" ||
            fail "AP $cpu_hex never entered the scheduler loop in $log"
        grep -Fq "on cpu=$cpu_hex" "$log" ||
            fail "no task queued on cpu=$cpu_hex in $log"
        grep -Fq "executed on cpu=$cpu_hex" "$log" ||
            fail "AP $cpu_hex never executed a scheduler task in $log"
        heartbeats="$(grep -Fc "heartbeat cpu=$cpu_hex" "$log" || true)"
        [ "${heartbeats:-0}" -ge 2 ] ||
            fail "AP $cpu_hex produced ${heartbeats:-0} heartbeats (need >=2) in $log"
        cpu=$((cpu + 1))
    done

    echo "[QEMU SMP SCHED] $FIRMWARE -smp $cpus: AP tasks executed and heartbeating on cpus 1..$expected_aps"
}

if [ "$FIRMWARE" = bios ]; then
    echo "[QEMU SMP SCHED] Building BIOS kernel with $MAKE_FLAGS"
    # QMJYOS_MAKE_VARS lets a host without native clang pass CC/LD/OBJCOPY.
    # shellcheck disable=SC2086
    make -B kernel.elf ${MAKE_FLAGS} ${QMJYOS_MAKE_VARS:-} >/dev/null
    [ -s kernel.elf ] || fail "BIOS kernel image is missing"
else
    echo "[QEMU SMP SCHED] Building UEFI kernel and ESP with $MAKE_FLAGS"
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

    echo "[QEMU SMP SCHED] $FIRMWARE with -smp $cpus (${TIMEOUT_SECONDS}s)"
    set +e
    timeout --signal=TERM --kill-after=5s "${TIMEOUT_SECONDS}s" \
        qemu-system-x86_64 "${qemu_args[@]}"
    qemu_status=$?
    set -e
    [ "$qemu_status" -eq 124 ] ||
        fail "QEMU exited unexpectedly with status $qemu_status"
    verify_log "$log" "$cpus"
    echo "[QEMU SMP SCHED PASS] $FIRMWARE -smp $cpus; log: $log"
done

echo "[QEMU SMP SCHED PASS] AP scheduler executed tasks on every enabled CPU."
echo "[QEMU SMP SCHED LIMIT] Functional validation only; stress and invariant coverage lives in qemu_smp_stress_test.sh."
