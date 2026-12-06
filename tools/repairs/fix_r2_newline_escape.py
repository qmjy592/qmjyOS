from pathlib import Path

p = Path("tools/repairs/qmjyOS_phase3_r2_tss_stack.py")
s = p.read_text(encoding="utf-8")

# Convert double-escaped newline sequences into Python newline escapes.
old = r"\\n"
new = r"\n"

count = s.count(old)
if count == 0:
    raise SystemExit("[ERROR] No double-escaped newline sequences found.")

s = s.replace(old, new)
compile(s, str(p), "exec")
p.write_text(s, encoding="utf-8")

print(f"[OK] Corrected {count} newline escape sequences.")
print("[OK] Repair script syntax verified.")
