#!/usr/bin/env python3
"""check_comment_blocks.py — one doc block, one `@brief`, and it opens the block.

WHY THIS EXISTS. The 2026-12-02 comment conversion (`b42e3799`) prepended `@brief` to blocks that
already carried one, so the tree says `@brief @brief Creates a handle that owns nothing.` in public
headers, private units and tests (`.ai/bugs/base-brief-tag-duplicated-by-conversion.md`). The corpus
treats a header's comment as its contract and `.github/copilot-instructions.md` asks every function
for `@brief`, so a doubled tag is not cosmetic: a generated API page renders the conversion's mistake
in the first line of every second declaration, and the rule's own counter-examples sit in the tree.

Nothing compiled the tag structure, so the regression landed green - `check_public_docs.py` counts
documented symbols, not duplicated tags. This gate is the cause fix; the sweep that removed the 356
duplicates is the repair.

THE TWO RULES, exactly:

  1. One block carries AT MOST ONE `@brief`. A `/** ... */` block and a run of `///` lines are both
     blocks; two `@brief` tags (on one line or apart) are a finding on the block's first line.
  2. `@brief` is the block's FIRST tag when the block carries one: a `@param` or `@details` line above
     it means the brief does not open the block, which is the shape the conversion also produced
     (a bare `@brief` line followed by the real one). ONE exception, because it is Doxygen's own
     file-block convention rather than a second brief: `@file` may stand above `@brief`.

WHAT IS NOT CHECKED: the prose, a tag's spelling, `@param` completeness (that is
`check_public_docs.py`), or blocks that document no symbol. Only the tag structure the conversion
broke is decided.

THE ESCAPE HATCH: a block carrying `drift-ok` is skipped - for a comment that must reproduce the
doubled shape (a record's quotation of the defect, a check's own docstring).

SELF-TEST: `--self-test` runs both rules on synthetic blocks in both directions.

Usage:
    python3 scripts/check_comment_blocks.py
    python3 scripts/check_comment_blocks.py --self-test
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCAN_ROOTS = [ROOT / "src", ROOT / "tests", ROOT / "tools"]
SOURCE_SUFFIXES = {".hpp", ".cpp", ".h", ".cc", ".cxx", ".inl", ".ipp"}
ESCAPE_MARKER = "drift-ok"

DOC_BLOCK_RE = re.compile(r"/\*\*.*?\*/", re.S)
LINE_DOC_RE = re.compile(r"^\s*///")
TAG_RE = re.compile(r"(?<![\w@])@([A-Za-z]\w*)")
BRIEF_RE = re.compile(r"(?<![\w@])@brief\b")


def block_lines(text: str) -> list[tuple[int, str]]:
    """(first line, whole block text) for every doc block: `/** ... */` and every `///` run."""
    blocks: list[tuple[int, str]] = []
    lines = text.splitlines()
    line_starts = [0]
    for index, char in enumerate(text):
        if char == "\n":
            line_starts.append(index + 1)

    def line_of(position: int) -> int:
        low, high = 0, len(line_starts) - 1
        while low < high:
            middle = (low + high + 1) // 2
            if line_starts[middle] <= position:
                low = middle
            else:
                high = middle - 1
        return low + 1

    for match in DOC_BLOCK_RE.finditer(text):
        blocks.append((line_of(match.start()), match.group(0)))
    run_start: int | None = None
    # The sentinel line flushes a run that ends at the end of the file.
    for number, line in enumerate(lines + [""], start=1):
        if LINE_DOC_RE.match(line):
            if run_start is None:
                run_start = number
        elif run_start is not None:
            blocks.append((run_start, "\n".join(lines[run_start - 1 : number - 1])))
            run_start = None
    blocks.sort()
    return blocks


def block_findings(name: str, first_line: int, block: str) -> list[str]:
    """The two rules over one block."""
    if ESCAPE_MARKER in block:
        return []
    findings: list[str] = []
    briefs = len(BRIEF_RE.findall(block))
    if briefs > 1:
        findings.append(f"{name}:{first_line}: the doc block carries {briefs} `@brief` tags (one per block)")
    if briefs > 0:
        tags = TAG_RE.findall(block)
        # Doxygen's file-block convention: `@file` names the unit, `@brief` follows it.
        file_block = len(tags) > 1 and tags[0] == "file" and tags[1] == "brief"
        if tags and tags[0] != "brief" and not file_block:
            findings.append(
                f"{name}:{first_line}: `@{tags[0]}` opens the doc block; `@brief` must be its first tag"
            )
    return findings


def check_sources(sources: dict[str, str]) -> list[str]:
    findings: list[str] = []
    for name in sorted(sources):
        for first_line, block in block_lines(sources[name]):
            findings.extend(block_findings(name, first_line, block))
    return findings


SELF_TEST_SOURCE = '''\
/**
 * @brief @brief Creates a handle that owns nothing.
 */
struct Doubled {};

/**
 * @param value The value.
 * @brief A brief that does not open the block.
 */
void late(int value);

/**
 * @brief An honest block.
 *
 * @param value The value.
 * @return The value.
 */
int honest(int value);

/**
 * @file self.hpp
 * @brief A file block: `@file` above the brief is the one allowed order.
 */

/// @brief One line.
/// @brief Another brief in the same run.
int run();

/// @brief @brief Exempt: this block quotes the defect. drift-ok
int exempt();
'''


def self_test() -> int:
    findings = check_sources({"Self.hpp": SELF_TEST_SOURCE})
    problems: list[str] = []
    if not any("Self.hpp:1" in finding and "carries 2" in finding for finding in findings):
        problems.append("the doubled tag was not reported")
    if not any("`@param` opens the doc block" in finding for finding in findings):
        problems.append("a brief after another tag was not reported")
    if not any("Self.hpp:25" in finding and "carries 2" in finding for finding in findings):
        problems.append("a doubled `///` run was not reported")
    if any("Self.hpp:13" in finding for finding in findings):
        problems.append("the honest block was reported")
    if any("Self.hpp:21" in finding for finding in findings):
        problems.append("the `@file` block was reported")
    if any("Self.hpp:30" in finding for finding in findings):
        problems.append("the drift-ok block was not exempt")
    for problem in problems:
        print(f"self-test: {problem}")
    if problems:
        print(f"self-test findings were: {findings}")
        return 1
    print("self-test: OK (doubled tags and a late brief are refused; honest, @file and exempt blocks pass).")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return self_test()
    paths = [
        path
        for root in SCAN_ROOTS
        if root.is_dir()
        for path in sorted(root.rglob("*"))
        if path.is_file() and path.suffix in SOURCE_SUFFIXES
    ]
    if not paths:
        print("check_comment_blocks: no source file found - the gate would silently cover nothing")
        return 1
    sources = {str(path.relative_to(ROOT)): path.read_text(encoding="utf-8", errors="replace") for path in paths}
    findings = check_sources(sources)
    for finding in findings:
        print(f"  {finding}")
    print(f"--- {len(findings)} finding(s) in {len(paths)} source file(s)")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
