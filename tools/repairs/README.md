# Repair and source-update tools / 修复与源码更新工具

`apply_source_snapshot.sh` applies the source-only archive prepared by the qmjyOS source audit. It validates archive paths and file types, optionally verifies SHA-256, backs up the existing source files under `build/repair-backups/`, extracts to a staging directory, overlays the source update, and then runs source syntax, Markdown, and BIOS/UEFI configuration checks.

The script deliberately preserves `.git/` and `build/` and does not delete unrelated local files. If post-apply validation fails, it restores the pre-update source snapshot. Review the printed backup path before running later build or runtime tests.

Example:

```sh
cd ~/qmjyOS
bash tools/repairs/apply_source_snapshot.sh \
  ~/storage/shared/qmjyOS-updated-source-20261204.tar.gz \
  "$HOME/qmjyOS" \
  EXPECTED_SHA256_FROM_THE_DELIVERY_MESSAGE
```

> **Current source audit (2026-12-04):** [Status, validation evidence and remaining blockers](../../docs/audit/SOURCE_AUDIT_2026-12-04_CN_EN.md).
