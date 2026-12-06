from pathlib import Path

path = Path("tools/repairs/qmjyOS_phase3_r2_tss_stack.py")
source = path.read_text(encoding="utf-8")

start = source.index('        stub_addition = stub + """')
end = source.index(
    "\n\n        init_anchor =",
    start
)

replacement = '''        stub_addition = """static uint64_t observed_tss_rsp0;

void qm_x86_64_tss_set_rsp0(uint64_t rsp0)
{
    observed_tss_rsp0 = rsp0;
}
"""
        # Insert only the test stub before main; do not duplicate serial_puts.
        main_anchor = "int main(void)\\\\n{"
        main_addition = stub_addition + "\\\\n" + main_anchor
        text = replace_once(text, main_anchor, main_addition, name)'''

source = source[:start] + replacement + source[end:]

loop_start = source.index(
    "        # Insert assertions after the test observes each switched task."
)
loop_end = source.index(
    "\n\n    updated[name] = text",
    loop_start
)

loop_replacement = '''        # Insert assertions after each successive task observation.
        search_from = 0
        for task_id in (1, 0, 1):
            anchor = (
                f"    assert(current_task != NULL && "
                f"current_task->id == {task_id}U);\\\\n"
            )
            position = text.find(anchor, search_from)
            if position < 0:
                fail(
                    f"{name}: cannot locate task {task_id} "
                    "observation in sequence."
                )

            addition = (
                anchor +
                f"    assert(observed_tss_rsp0 == "
                f"task_kernel_stack_top({task_id}));\\\\n"
            )
            text = (
                text[:position] +
                addition +
                text[position + len(anchor):]
            )
            search_from = position + len(addition)'''

source = source[:loop_start] + loop_replacement + source[loop_end:]

path.write_text(source, encoding="utf-8")
print("[OK] R2 test patch logic corrected.")
