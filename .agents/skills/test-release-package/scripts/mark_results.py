"""Fills one OS's result column of a TESTING copy from a JSON map of case IDs to marks.

Usage:
    python -I mark_results.py <report.md> <Windows|Linux|macOS> <results.json>

results.json: {"CLI-PRS-01": "✅", "UI-HW-35": "⚠️", ...}

Only rows whose ID is in the map are changed, and only in the "Result: <OS>" column. Line endings
and column widths are kept. Prints the number of test cases in the column (N for progress
updates), the number of cells written, IDs from the map that were not found, pre-marked ⚠️ cells
(cases that may not apply to this OS) that were overwritten, and case IDs still marked ⬜.
"""

import json
import re
import sys

if len(sys.argv) != 4:
    print(__doc__)
    sys.exit(2)

path, os_name, results_path = sys.argv[1:]
header = f"Result: {os_name}"
with open(results_path, encoding="utf-8") as results_file:
    marks = json.load(results_file)

with open(path, encoding="utf-8", newline="") as report_file:
    text = report_file.read()
newline = "\r\n" if "\r\n" in text else "\n"
lines = text.split(newline)

column = None
written = set()
total = 0
still_open = []
overwritten_na = []
for index, line in enumerate(lines):
    if not line.startswith("|"):
        column = None
        continue
    cells = line.split("|")
    names = [cell.strip() for cell in cells]
    if header in names:
        column = names.index(header)
        continue
    if column is None or not re.match(r"[A-Z]+(-[A-Z]+)*-\d+$", names[1]):
        continue
    case_id = names[1]
    total += 1
    if case_id in marks:
        if names[column] == "⚠️" and marks[case_id] != "⚠️":
            overwritten_na.append(case_id)
        width = len(cells[column])
        cells[column] = (" " + marks[case_id]).ljust(width)
        lines[index] = "|".join(cells)
        written.add(case_id)
    elif names[column] == "⬜":
        still_open.append(case_id)

with open(path, "w", encoding="utf-8", newline="") as file:
    file.write(newline.join(lines))

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8")
print(f"total cases: {total}")
print(f"written: {len(written)}")
print(f"not found: {sorted(set(marks) - written)}")
print(
    "overwrote a pre-marked ⚠️ (check the case really applies to "
    f"{os_name}): {overwritten_na}"
)
print(f"still not run: {still_open}")
