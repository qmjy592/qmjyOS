#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$ROOT_DIR"

FIRMWARE="${1:-}"
RUN_ID="${QMJYOS_SMP_RUN_ID:-$(date +%Y%m%d-%H%M%S)-$$}"
EVIDENCE_ROOT="${QMJYOS_SMP_EVIDENCE_DIR:-build/test-evidence/qemu-smp}"
TIMEOUT_SECONDS="${QMJYOS_SMP_TIMEOUT:-45}"

fail() {
    echo "[QEMU SMP BRING-UP FAIL] $*" >&2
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

resolve_ovmf() {
    OVMF_CODE="${OVMF_CODE:-/usr/share/OVMF/OVMF_CODE_4M.fd}"
    OVMF_VARS="${OVMF_VARS:-${OVMF_CODE/OVMF_CODE/OVMF_VARS}}"
    [ -s "$OVMF_CODE" ] || fail "OVMF CODE firmware missing: $OVMF_CODE"
    [ -s "$OVMF_VARS" ] || fail "OVMF VARS firmware missing: $OVMF_VARS"
}

verify_log() {
    local log="$1"
    local cpus="$2"
    local cpu
    local marker
    local line

    verify_pair() {
        local line="$1"
        local minimum="$2"
        local description="$3"
        local first
        local second

        if [[ ! "$line" =~ rx=0x([[:xdigit:]]+)[[:space:]]+eoi=0x([[:xdigit:]]+) ]]; then
            fail "Missing receive/EOI counts for $description: $line"
        fi
        first=$((16#${BASH_REMATCH[1]}))
        second=$((16#${BASH_REMATCH[2]}))
        [ "$first" -ge "$minimum" ] ||
            fail "Too few received IPIs for $description: $first"
        [ "$first" -eq "$second" ] ||
            fail "IPI receive and EOI counts differ for $description: $first/$second"
    }

    verify_timer() {
        local line="$1"
        local ticks
        local eoi

        if [[ ! "$line" =~ ticks=0x([[:xdigit:]]+)[[:space:]]+eoi=0x([[:xdigit:]]+) ]]; then
            fail "Missing timer/EOI counts: $line"
        fi
        ticks=$((16#${BASH_REMATCH[1]}))
        eoi=$((16#${BASH_REMATCH[2]}))
        [ "$ticks" -ge 4 ] ||
            fail "AP received fewer than four timer interrupts: $ticks"
        [ "$ticks" -eq "$eoi" ] ||
            fail "AP timer and EOI counts differ: $ticks/$eoi"
    }

    grep -Fq "[SMP] CPU online logical=0 apic=0x00000000" "$log" ||
        fail "BSP online marker missing: $log"
    grep -Fq "[SMP] BSP timer ticks unchanged during AP timer validation" "$log" ||
        fail "AP timers changed BSP tick state or validation marker missing: $log"
    for ((cpu = 1; cpu < cpus; ++cpu)); do
        printf -v marker '[SMP] CPU online logical=0x%08X apic=0x%08X' \
            "$cpu" "$cpu"
        grep -Fq "$marker" "$log" || fail "CPU online marker missing: $marker"
        printf -v marker '[SMP] LAPIC timer online logical=0x%08X' "$cpu"
        line="$(grep -F "$marker" "$log" | head -n 1)" ||
            fail "AP timer interrupt marker missing: $marker"
        verify_timer "$line"
        printf -v marker '[SMP] IPI BSP->AP logical=0x%08X' "$cpu"
        line="$(grep -F "$marker" "$log" | head -n 1)" ||
            fail "BSP-to-AP IPI marker missing: $marker"
        verify_pair "$line" 2 "$marker"
        printf -v marker '[SMP] IPI counters logical=0x%08X' "$cpu"
        line="$(grep -F "$marker" "$log" | head -n 1)" ||
            fail "Per-CPU IPI counter marker missing: $marker"
        verify_pair "$line" 2 "$marker"
    done
    line="$(grep -F '[SMP] IPI counters logical=0x00000000' "$log" | head -n 1)" ||
        fail "BSP IPI counter marker missing: $log"
    verify_pair "$line" 2 "BSP IPI counter"
    line="$(grep -F '[SMP] IPI AP->BSP source=0x00000001 target=0x00000000' "$log" | head -n 1)" ||
        fail "AP-to-BSP IPI marker missing: $log"
    verify_pair "$line" 2 "AP-to-BSP IPI"
    if [ "$cpus" -ge 3 ]; then
        line="$(grep -F '[SMP] IPI AP->AP source=0x00000001 target=0x00000002' "$log" | head -n 1)" ||
            fail "AP-to-AP IPI marker missing: $log"
        verify_pair "$line" 2 "AP-to-AP IPI"
    fi
    grep -Fq "[SMP] AP startup sequence completed for enabled CPUs." "$log" ||
        fail "AP startup completion marker missing: $log"
    grep -Fq "[SMP] APs online; 0x00000000 startup attempts failed." "$log" ||
        fail "AP startup reported failed CPUs: $log"
    grep -Fq "Scheduler initialized" "$log" ||
        fail "Kernel did not reach scheduler initialization: $log"
    if grep -Eq 'KERNEL PANIC|Exception:|startup attempts failed; 0x' "$log"; then
        fail "Kernel reported an exception or AP startup failure: $log"
    fi
}

for cpus in 2 4; do
    evidence_dir="$EVIDENCE_ROOT/$FIRMWARE-$cpus"
    mkdir -p "$evidence_dir"
    log="$evidence_dir/serial-$RUN_ID.log"
    [ ! -e "$log" ] || fail "Refusing to overwrite evidence log: $log"

    if [ "$FIRMWARE" = bios ]; then
        [ -s kernel.elf ] || fail "BIOS kernel image is missing"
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
        resolve_ovmf
        esp="build/qboot-uefi/esp"
        [ -s "$esp/EFI/BOOT/BOOTX64.EFI" ] ||
            fail "UEFI boot application is missing"
        [ -s "$esp/EFI/QMJYOS/KERNEL64-UEFI.ELF" ] ||
            fail "UEFI kernel image is missing"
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

    echo "[QEMU SMP BRING-UP] $FIRMWARE with -smp $cpus"
    set +e
    timeout --signal=TERM --kill-after=5s "${TIMEOUT_SECONDS}s" \
        qemu-system-x86_64 "${qemu_args[@]}"
    qemu_status=$?
    set -e
    [ "$qemu_status" -eq 124 ] ||
        fail "QEMU exited unexpectedly with status $qemu_status"
    verify_log "$log" "$cpus"
    echo "[QEMU SMP BRING-UP PASS] $FIRMWARE -smp $cpus; log: $log"
done

echo "[QEMU SMP BRING-UP PASS] AP timers repeated with EOI; fixed-vector BSP/AP IPI routes passed."
echo "[QEMU SMP BRING-UP LIMIT] No AP task scheduling, migration, or TLB shootdown was enabled."
