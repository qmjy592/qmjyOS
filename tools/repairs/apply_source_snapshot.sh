#!/usr/bin/env bash
# Apply a source-only qmjyOS snapshot without touching .git or build/.
set -Eeuo pipefail

ARCHIVE="${1:?usage: apply_source_snapshot.sh ARCHIVE ROOT [EXPECTED_SHA256]}"
ROOT="${2:-$HOME/qmjyOS}"
EXPECTED_SHA256="${3:-}"
ROOT="$(CDPATH= cd -- "$ROOT" && pwd -P)"

for tool in tar sha256sum python3; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "[FAIL] Required command not found: $tool" >&2
        exit 1
    }
done
[[ -f "$ARCHIVE" ]] || { echo "[FAIL] Archive not found: $ARCHIVE" >&2; exit 1; }
[[ -f "$ROOT/Makefile" && -f "$ROOT/config/modules.conf" ]] || {
    echo "[FAIL] Target is not a qmjyOS source tree: $ROOT" >&2
    exit 1
}

ACTUAL_SHA="$(sha256sum "$ARCHIVE" | awk '{print $1}')"
if [[ -n "$EXPECTED_SHA256" && "$ACTUAL_SHA" != "$EXPECTED_SHA256" ]]; then
    echo "[FAIL] SHA-256 mismatch" >&2
    echo " expected: $EXPECTED_SHA256" >&2
    echo " actual:   $ACTUAL_SHA" >&2
    exit 1
fi

echo "[VERIFY] Archive SHA-256: $ACTUAL_SHA"
STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
BACKUP_DIR="$ROOT/build/repair-backups/source-snapshot-$STAMP"
STAGE_DIR="$ROOT/build/source-snapshot-stage-$STAMP"
BACKUP="$BACKUP_DIR/pre-update-source.tar.gz"
MANIFEST="$BACKUP_DIR/pre-update-files.txt"
mkdir -p "$BACKUP_DIR" "$STAGE_DIR"

# Validate archive paths and types before extracting anything.
python3 - "$ARCHIVE" <<'PY'
import pathlib, sys, tarfile
archive = pathlib.Path(sys.argv[1])
required = {
    "Makefile", "config/modules.conf", ".github/workflows/c-cpp.yml",
    "tools/ci/check_sources.sh", "tools/ci/check_docs.py",
    "tools/repairs/apply_source_snapshot.sh",
}
seen = set()
with tarfile.open(archive, "r:gz") as tf:
    for member in tf.getmembers():
        name = member.name
        path = pathlib.PurePosixPath(name)
        parts = [p for p in path.parts if p not in ("", ".")]
        if path.is_absolute() or ".." in parts:
            raise SystemExit(f"[FAIL] Unsafe archive path: {name}")
        if not (member.isfile() or member.isdir()):
            raise SystemExit(f"[FAIL] Unsupported archive entry type: {name}")
        normalized = "/".join(parts).rstrip("/")
        if normalized:
            seen.add(normalized)
missing = sorted(required - seen)
if missing:
    raise SystemExit("[FAIL] Required source files missing: " + ", ".join(missing))
print(f"[VERIFY] Archive entries: {len(seen)}; required files present; paths safe.")
PY

# Record the existing source inventory and create a restorable source backup.
python3 - "$ROOT" "$MANIFEST" <<'PY'
import os, pathlib, sys
root = pathlib.Path(sys.argv[1])
manifest = pathlib.Path(sys.argv[2])
items = []
for current, dirs, files in os.walk(root):
    rel = pathlib.Path(current).relative_to(root)
    dirs[:] = [d for d in dirs if d not in {".git", "build"}]
    for filename in files:
        path = pathlib.Path(current) / filename
        items.append(path.relative_to(root).as_posix())
manifest.write_text("\n".join(sorted(items)) + "\n", encoding="utf-8")
print(f"[BACKUP] Existing source files recorded: {len(items)}")
PY

tar -czf "$BACKUP" \
    --exclude='./.git' --exclude='./build' \
    --exclude='*.o' --exclude='*.d' --exclude='*.elf' \
    --exclude='*.bin' --exclude='*.iso' --exclude='*.img' \
    --exclude='*.log' -C "$ROOT" .

tar -xzf "$ARCHIVE" --no-same-owner -C "$STAGE_DIR"

rollback() {
    echo "[ROLLBACK] Restoring pre-update source snapshot..." >&2
    python3 - "$ARCHIVE" "$ROOT" "$MANIFEST" <<'PY'
import os, pathlib, sys, tarfile
archive, root_s, manifest_s = sys.argv[1:]
root = pathlib.Path(root_s)
old = set(pathlib.Path(manifest_s).read_text(encoding="utf-8").splitlines())
with tarfile.open(archive, "r:gz") as tf:
    for member in tf.getmembers():
        if not member.isfile():
            continue
        parts = [p for p in pathlib.PurePosixPath(member.name).parts if p not in ("", ".")]
        rel = "/".join(parts)
        if rel and rel not in old:
            target = root.joinpath(*parts)
            try:
                target.relative_to(root)
            except ValueError:
                continue
            if target.is_file() or target.is_symlink():
                target.unlink()
PY
    tar -xzf "$BACKUP" --no-same-owner -C "$ROOT"
    echo "[ROLLBACK] Backup retained at: $BACKUP" >&2
}

if ! cp -a "$STAGE_DIR/." "$ROOT/"; then
    rollback
    exit 1
fi

if ! (cd "$ROOT" && \
    bash tools/ci/check_sources.sh && \
    python3 tools/ci/check_docs.py && \
    sh tools/qbuild/qbuild config --arch x86_64 --boot bios --jobs 2 && \
    sh tools/qbuild/qbuild config --arch x86_64 --boot uefi --jobs 2); then
    rollback
    exit 1
fi

rm -rf "$STAGE_DIR"
echo "[PASS] Source snapshot applied and source/config checks passed."
echo "[BACKUP] $BACKUP"
echo "[NOTE] .git/ and build/ were preserved; no existing source files were deleted."
echo "[NEXT] Run the BIOS/UEFI build and runtime tests before accepting Phase 3/4."
