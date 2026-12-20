#!/usr/bin/env python3
"""Validate maintained Markdown files and their repository-local links."""
from __future__ import annotations

import re
import sys
from pathlib import Path
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[2]
EXCLUDED = {".git", "build", "__pycache__", ".venv", "venv"}
LINK = re.compile(r"(?<!!)\[[^\]]*\]\(([^)]+)\)")
FENCE = re.compile(r"^\s*(```+|~~~+)", re.MULTILINE)


def is_excluded(path: Path) -> bool:
    return any(part in EXCLUDED for part in path.relative_to(ROOT).parts)


def main() -> int:
    docs = sorted(p for p in ROOT.rglob("*.md") if p.is_file() and not is_excluded(p))
    failures: list[str] = []
    checked_links = 0
    for doc in docs:
        try:
            raw = doc.read_bytes()
            text = raw.decode("utf-8")
        except (OSError, UnicodeDecodeError) as exc:
            failures.append(f"{doc.relative_to(ROOT)}: unreadable UTF-8 Markdown: {exc}")
            continue
        rel = doc.relative_to(ROOT)
        if raw and not raw.endswith(b"\n"):
            failures.append(f"{rel}: missing final newline")
        fences = FENCE.findall(text)
        if len(fences) % 2:
            failures.append(f"{rel}: unmatched fenced-code delimiter")
        for match in LINK.finditer(text):
            target_text = match.group(1).strip().split()[0].strip("<>")
            if not target_text or target_text.startswith("#"):
                continue
            if re.match(r"^[A-Za-z][A-Za-z0-9+.-]*:", target_text):
                continue
            local = unquote(target_text.split("#", 1)[0].split("?", 1)[0])
            if not local:
                continue
            target = (doc.parent / local).resolve()
            try:
                target.relative_to(ROOT)
            except ValueError:
                failures.append(f"{rel}: link escapes repository: {target_text}")
                continue
            checked_links += 1
            if not target.exists():
                failures.append(f"{rel}: broken local link: {target_text}")

    print(f"[DOCS] Markdown files checked: {len(docs)}")
    print(f"[DOCS] Repository-local links checked: {checked_links}")
    if failures:
        for item in failures:
            print(f"[FAIL] {item}", file=sys.stderr)
        print(f"[DOCS FAIL] {len(failures)} issue(s)", file=sys.stderr)
        return 1
    print("[DOCS PASS] UTF-8, final newlines, code fences and local links are valid.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
