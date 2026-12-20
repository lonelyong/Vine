#!/usr/bin/env python3
"""Checks that the living graphics documents only name units that exist, and that the backend guide
names every unit.

The repository keeps two living documents that name units: the backend guide
(``docs/guides/graphics-backends.md``: the contract, the intentional differences, the support matrix
and the backend unit map) and the module guide (``docs/guides/graphics.md``: the SDK's concepts, the frame
and the authoring rules). Both rot in one direction: a unit is renamed or deleted and the sentence
that named it survives. That is not compile-checked, and it is not visible in review, so it
accumulates until a reader follows a pointer that leads nowhere (``drawScreenTexture`` outlived the
function by two weeks; ``renderOffscreenTarget`` and ``window_layers`` described a model that had been
replaced).

Only the claims a script can decide EXACTLY are gated:

  1. A ``Foo.hpp`` / ``Foo.cpp`` a living document names must exist. Prose can be wrong in ways a regex
     cannot judge (a sentence may name a symbol that is deliberately absent, or a foreign type), so
     only UNIT files are checked - a renamed or deleted unit is exactly the drift that hurts a reader
     following the module map. This applies to EVERY document in ``DOCS``.
  2. Every unit under the backend plugin (``src/plugins/gfx_backend_vk``: its ``src/`` and its
     ``include/vine/backend_vk/``) must be named by the document whose
     job is the unit map (``COVERAGE_DOCS``). The map is part of what that document is for; a unit
     nobody documented is a hole. A second document naming the unit must not paper over that hole,
     so the coverage rule reads the map document alone, not the union of all documents.
  3. A code fence must end where the page means it to end: an unclosed fence, or one interrupted by a
     line that starts another block, renders whole sections as code - and because every other rule
     here skips fenced blocks, it hides that damage from all of them (see ``fence_findings``).
  4. A ``Class::member`` a living document names must name a member the SDK declares (or one it
     inherits from a base the SDK declares). The resolver is ``check_header_symbols.py``'s - one rule,
     one implementation - so a class the SDK does not declare (Qt's, a namespace, another engine's
     type in a comparison table) is skipped and only the SDK's own vocabulary is judged. It catches
     the sentence that taught a removed setter (review 41 V9: ``RenderPass::setDepthView`` survived the
     API in these pages).

What is skipped, on purpose:
  * fenced code blocks (``\\`\\`\\``` ...) — a snippet is not a claim about the module's files;
  * sections whose heading is marked as history (``历史登记`` / ``不再更新``) — they record what
    the code USED to be, and deleted units are their point;
  * a line carrying ``<!-- drift-ok -->`` — the escape hatch for a sentence that must name
    something absent.

Exit code 1 with a list of findings, 0 when the docs agree with the tree.

Usage:
    python3 scripts/check_doc_symbols.py
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_header_symbols import REFERENCE_RE, SDK_GLOB, resolve, symbol_table  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
PLUGIN = ROOT / "src" / "plugins" / "gfx_backend_vk"
DOCS = [
    ROOT / "docs" / "guides" / "graphics-backends.md",
    ROOT / "docs" / "guides" / "graphics.md",
]
# The document whose job is the backend's unit map: rule 2 reads this one alone, so a second document cannot
# make an undocumented unit look documented.
COVERAGE_DOCS = [
    ROOT / ".ai" / "design" / "vk-backend.md",
]
# Directories whose units the docs are expected to map. RECURSIVE: the backend keeps its units in
# `src/{internal,shell,support}` (and `include/vine/backend_vk/{internal,shell,support}`), and a walk that
# stopped at the top level would only see the flat files that are left - which is exactly how this
# script silently stopped covering the architecture it was written for (the finding that put the recursion here).
MAPPED_DIRS = [PLUGIN / "src", PLUGIN / "include" / "vine" / "backend_vk"]
# Where a unit mention is looked for when deciding whether it names SOMETHING: every unit this repository
# has, so a doc sentence may name the SDK's `RenderBackend.hpp` or a framework unit without being drift.
# The prefix list this replaces only knew the old flat names (`Vsg*`, `SceneBridge*`, ...), so it neither
# recognised the rewrite's units nor could tell a stale mention of a deleted one from a foreign unit.
KNOWN_UNIT_ROOTS = ["src", "tests", "tools", "cmake"]
FROZEN_SECTION_MARKERS = ("历史登记", "不再更新", "历史）")
# An HTML comment, so that a sentence DESCRIBING the escape hatch (and therefore mentioning its
# name in backticks) cannot exempt itself the way a bare marker word would.
DRIFT_OK_MARKER = "<!-- drift-ok -->"

UNIT_RE = re.compile(r"`([A-Za-z_][A-Za-z0-9_]*\.(?:hpp|cpp))`")
# A fence line, with the info string a CLOSING fence may not carry (see `fence_findings`).
FENCE_RE = re.compile(r"^\s*(`{3,}|~{3,})(.*)$")
# A fenced block that declares which compiled file it is: `// example: tests/test_graphics/GuideExample.cpp`.
EXAMPLE_MARKER = re.compile(r"^\s*//\s*example:\s*(\S+)\s*$")
# A trailing `//` comment in C++ code. The examples carry prose comments in the page's language and
# different ones in the file, so the comparison is on statements alone.
TRAILING_COMMENT = re.compile(r"//.*$")


def example_findings(path: Path, text: str) -> list[str]:
    """Return one finding per statement a marked code block carries that its compiled file does not."""
    findings: list[str] = []
    lines = text.splitlines()
    index = 0
    while index < len(lines):
        if not FENCE_RE.match(lines[index]):
            index += 1
            continue
        start = index
        index += 1
        block: list[str] = []
        while index < len(lines) and not FENCE_RE.match(lines[index]):
            block.append(lines[index])
            index += 1
        index += 1
        if not block:
            continue
        marked = EXAMPLE_MARKER.match(block[0])
        if marked is None:
            continue
        target = ROOT / marked.group(1)
        if not target.is_file():
            findings.append(f"{path.name}:{start + 1}: the block names {marked.group(1)}, which does not exist")
            continue
        compiled = {
            " ".join(TRAILING_COMMENT.sub("", line).split())
            for line in target.read_text(encoding="utf-8", errors="replace").splitlines()
        }
        for offset, line in enumerate(block[1:], start=start + 2):
            statement = " ".join(TRAILING_COMMENT.sub("", line).split())
            if not statement:
                continue  # a comment-only or blank line: the two copies may word their prose differently
            if statement not in compiled:
                findings.append(
                    f"{path.name}:{offset}: the compiled copy {marked.group(1)} has no statement `{statement}`"
                )
    return findings


def fence_findings(path: Path, text: str) -> list[str]:
    """Return one finding per code fence that cannot be read the way the page clearly means it.

    A fence is a claim about EVERYTHING after it: the page's own rules skip fenced blocks (see `check_doc` and
    `example_findings`), so an unclosed one silently swallows whole sections and no other rule here can see it -
    which is how a stray block tail and two orphan fences hid the module guide's §3.4 pass table and all of §3.5
    from every gate (review 6, 2026-11-19) while the fence COUNT stayed even.

    Two shapes are decided, both exactly:
      * a fence inside a fenced block that carries an info string (```` ```cpp ````) - CommonMark allows a CLOSING
        fence no info string, so that line starts a new block and everything between the two reads as code;
      * a fence that is never closed by the end of the document.
    """
    findings: list[str] = []
    opened_at = 0
    marker = ""
    for number, line in enumerate(text.splitlines(), start=1):
        match = FENCE_RE.match(line)
        if match is None:
            continue
        fence = match.group(1)
        info = match.group(2).strip()
        if opened_at == 0:
            opened_at = number
            marker = fence[0]
            continue
        if info:
            findings.append(
                f"{path.name}:{number}: the code fence opened at line {opened_at} is interrupted by "
                f"`{fence}{info}`, which starts a new block: every line between them renders as code"
            )
            opened_at = number
            marker = fence[0]
            continue
        if fence[0] != marker:
            findings.append(
                f"{path.name}:{number}: `{fence}` closes the `{marker}` fence opened at line {opened_at}: "
                "one block cannot be opened with one marker and closed with the other"
            )
        opened_at = 0
    if opened_at != 0:
        findings.append(f"{path.name}:{opened_at}: this code fence is never closed")
    return findings


def units_of(directory: Path) -> set[str]:
    """Names of every unit file under @p directory, at any depth."""
    if not directory.is_dir():
        return set()
    return {entry.name for entry in directory.rglob("*") if entry.suffix in (".hpp", ".cpp")}


def known_units() -> set[str]:
    """Names of every unit this repository has (see KNOWN_UNIT_ROOTS).

    A doc sentence may name a unit that is not this plugin's - the SDK's, the framework's, a test's - and
    that is not drift. What IS drift is a backticked unit name that matches nothing anywhere in the tree:
    either a unit was renamed or deleted and the sentence stayed, or the sentence has a typo. Both are what
    a reader following the pointer hits.
    """
    names: set[str] = set()
    for root in KNOWN_UNIT_ROOTS:
        names |= units_of(ROOT / root)
    return names


def living_lines(text: str):
    """(line number, line) for every line a living document STATES: fences and frozen history skipped.

    A frozen section stays frozen for its SUB-sections too: the history tables carry their own headings
    (`### 13.5 ...`), and those must not un-freeze the section they belong to.
    """
    frozen_level = 0
    in_fence = False
    for number, line in enumerate(text.splitlines(), start=1):
        if FENCE_RE.match(line):
            in_fence = not in_fence
            continue
        if in_fence:
            continue
        heading = re.match(r"^(#{1,6})\s", line)
        if heading:
            level = len(heading.group(1))
            if level <= frozen_level:
                frozen_level = 0
            if any(marker in line for marker in FROZEN_SECTION_MARKERS):
                frozen_level = level
            continue
        if frozen_level != 0:
            continue
        yield number, line


def check_doc(path: Path, unit_names: set[str], known: set[str], text: str) -> list[str]:
    """Return one finding per unit the doc names but the tree does not have."""
    findings: list[str] = []
    for number, line in living_lines(text):
        if DRIFT_OK_MARKER in line:
            continue
        for mentioned in UNIT_RE.findall(line):
            if mentioned in known or mentioned in unit_names:
                continue  # a unit this repository has (the plugin's own included)
            findings.append(f"{path.name}:{number}: no such unit: `{mentioned}`")
    return findings


def member_findings(path: Path, types, text: str) -> list[str]:
    """One finding per `Class::member` the page names that the SDK does not declare.

    The resolver is `check_header_symbols.py`'s (one rule, one implementation): a class the SDK does
    not declare is skipped, so a page may name Qt's `QObject::tr`, a namespace, or another engine's
    type in a comparison table; a class it does declare must have the member.
    """
    findings: list[str] = []
    for number, line in living_lines(text):
        if DRIFT_OK_MARKER in line:
            continue
        for class_name, member in REFERENCE_RE.findall(line):
            if member == "operator":
                continue  # an operator's spelling is punctuation, not an identifier
            if resolve(types, class_name, member, set()) is False:
                findings.append(f"{path.name}:{number}: no such member: `{class_name}::{member}`")
    return findings


def print_doc_texts(docs: list[Path]) -> str:
    """Concatenation of the given docs, for the coverage rule."""
    return "\n".join(path.read_text(encoding="utf-8", errors="replace") for path in docs)


def main() -> int:
    findings: list[str] = []
    missing_docs = [path for path in DOCS if not path.is_file()]
    if missing_docs:
        for path in missing_docs:
            print(f"doc drift: missing document: {path.relative_to(ROOT)}")
        return 1

    unit_names: set[str] = set()
    for directory in MAPPED_DIRS:
        unit_names |= units_of(directory)
    known = known_units()

    sdk_sources = {
        str(path.relative_to(ROOT)): path.read_text(encoding="utf-8", errors="replace")
        for path in sorted(ROOT.glob(SDK_GLOB))
    }
    if not sdk_sources:
        findings.append(f"{SDK_GLOB} matched no file - the member rule would silently cover nothing")
    symbol_types = symbol_table(sdk_sources)

    for doc in DOCS:
        doc_text = doc.read_text(encoding="utf-8", errors="replace")
        findings.extend(check_doc(doc, unit_names, known, doc_text))
        findings.extend(member_findings(doc, symbol_types, doc_text))
        findings.extend(example_findings(doc, doc_text))
        findings.extend(fence_findings(doc, doc_text))

    # Rule 2: the map has to cover the tree — a unit nobody documented is a hole in it.
    all_text = print_doc_texts(COVERAGE_DOCS)
    for unit in sorted(unit_names):
        if re.search(rf"\b{re.escape(Path(unit).stem)}\b", all_text) is None:
            findings.append(f"{unit}: no living document names this unit")

    if findings:
        print("doc drift: the living documents and the tree disagree:")
        for finding in findings:
            print(f"  {finding}")
        print(f"\n{len(findings)} finding(s); fix the doc (or add the escape-hatch comment if the line"
              " must name something absent).")
        return 1
    print(f"OK — {len(DOCS)} living document(s) and {len(unit_names)} unit(s) agree.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
