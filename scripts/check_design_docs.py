#!/usr/bin/env python3
"""Check `.ai/design/*.md` against the repository's design-doc template.

The template is defined in `.github/skills/design-docs/SKILL.md` and summarised in
`.github/copilot-instructions.md`. This script checks the parts a machine can decide:

  R1  The status / last-verified / scope / source block is at the top.
  R2  The ten chapters are present, in order, with numbered headings.
  R3  Subsections are numbered (`1.1`, `3.2.1`).
  R4  Chapter titles carry no dates or review-round labels.
  R5  A document with a 功能点 chapter has at least one `F#`; each of C/R/T/N/D
      appears somewhere in the document (the template uses stable IDs even when a
      chapter is short).
  R6  Numbered items appear in ascending numeric order, in the two forms the
      template uses: `### N.M` subsections and `N.M **A design point**` lines.
      An inserted point that lands at the end of a chapter reads as an appendix;
      the numbers are how a reader finds "the ninth design point", so the order
      is the number's meaning. IDs are stable across a reorder - move the block,
      never renumber it.
  R7  A name in the public-interface chapter's tables exists somewhere in the
      tree. That chapter is a list of claims about the code, and a renamed or
      deleted symbol left behind is exactly the drift that sends a reader to a
      function that is not there (`historySize` outlived `historyCount`, and
      `getBoolAsync` never existed). Only the first cell of a table row is read -
      the template puts the names there - and only as a word in the tree, so
      prose stays out of reach. A line carrying `<!-- drift-ok -->` is exempt.
  R8  A stable ID (`F#` / `C#` / `R#` / `T#` / `N#` / `D#`) is defined in ONE
      feature area. The IDs exist so a page can say "see F7" and be followed, so
      two rows claiming `F14` make every cross-reference to it a coin toss -
      `graphics-architecture.md` carried a `Composition` and a `Compilation` F14
      for months, and nothing failed. A repeat is allowed only between a
      subsection and its own child (`3.1` indexing, `3.1.1` elaborating), which
      is how a feature index and its detail tables are written; anywhere else a
      new ID takes the next free number and stays where the fact belongs.
  R9  A test the acceptance chapter names is marked the way the suites spell it
      (`Suite.Case`), and when the suite is a name the tree carries, the case
      must be there too. The chapter is the link between a criterion and the
      code that proves it, and a renamed case leaves a reader (and a reviewer)
      looking for a test that no longer exists - `robotstudio.md`'s `T27` named
      the panel test two batches after the panel replaced it, and nothing read
      the citation. A bare case name is not judged: it is indistinguishable
      from any other identifier, so the rule resolves only the qualified
      spelling; a trailing `*` matches a prefix.

Usage:
    python3 scripts/check_design_docs.py [--strict]

Without `--strict`, R5 is a warning; with it, every finding fails.
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DESIGN = ROOT / ".ai" / "design"

# The chapter order, with the words that identify each chapter. Keeping the
# accepted spellings narrow is deliberate: a different name is a different
# structure, and the point is that every design doc reads the same way.
# The English spellings are the only vocabulary (ADR-2026-11-17-documentation-
# language, third amendment of 2026-11-18): the Chinese set left when the corpus
# finished converting.
CHAPTERS = [
    ("1", ("Overview",)),
    ("2", ("Design Points",)),
    ("3", ("Features",)),
    ("4", ("Public Interface",)),
    ("5", ("Constraints", "Requirements", "Invariants")),
    ("6", ("Caveats", "Traps")),
    ("7", ("Rejected",)),
    ("8", ("Tests", "Acceptance")),
    ("9", ("Status", "Evolution")),
    ("10", ("References",)),
]

# One entry per required status-block fact. The template is English only, so the block states each
# fact in English.
META = (
    ("Status",),
    ("Last verified",),
    ("Scope",),
    ("Sources",),
)
H2 = re.compile(r"^##\s+(\d+)\.\s+(.*)$")
H3 = re.compile(r"^###\s+(\d+)\.(\d+)(?:\.(\d+))?\s+(.*)$")
DATE_OR_ROUND = re.compile(r"20\d\d-\d\d-\d\d|\bround\b|\brevision\b", re.IGNORECASE)

# R7 reads the tree once: where a public-interface name is allowed to be found. Tests and cmake are
# included because a design page may legitimately name a test or a CMake function as part of the surface.
CODE_ROOTS = ("src", "cmake", "tools", "tests")
CODE_SUFFIXES = {".hpp", ".h", ".cpp", ".c", ".cmake", ".in"}
BACKTICK = re.compile(r"`([^`]+)`")
IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
DRIFT_OK = "<!-- drift-ok -->"

_names: set[str] | None = None


def code_names() -> set[str]:
    """Every identifier the tree contains, tokenised once per run."""
    global _names
    if _names is None:
        names: set[str] = set()
        for root in CODE_ROOTS:
            base = ROOT / root
            if not base.is_dir():
                continue
            for path in sorted(base.rglob("*")):
                if not path.is_file():
                    continue
                if path.suffix not in CODE_SUFFIXES and path.name != "CMakeLists.txt":
                    continue
                names.update(IDENTIFIER.findall(path.read_text(encoding="utf-8", errors="ignore")))
        _names = names
    return _names


def design_docs() -> list[pathlib.Path]:
    """Every design document, sorted by name."""
    return sorted(DESIGN.glob("*.md"))


def check(path: pathlib.Path) -> list[str]:
    """Return the findings for one document; the strings start with ERROR/WARN."""
    text = path.read_text(encoding="utf-8", errors="ignore")
    lines = text.splitlines()
    findings: list[str] = []

    head = "\n".join(lines[:30])
    for family in META:
        if not any(token in head for token in family):
            findings.append(f"ERROR {path.name}: missing `{' / '.join(family)}` in the top block")

    h2 = []
    in_fence = False
    for number, line in enumerate(lines, start=1):
        if line.strip().startswith("```"):
            in_fence = not in_fence
            continue
        if in_fence:
            continue
        match = H2.match(line)
        if match:
            h2.append((number, match.group(1), match.group(2).strip()))
    numbers = [item[1] for item in h2]
    expected = [item[0] for item in CHAPTERS]
    if numbers != expected:
        findings.append(
            f"ERROR {path.name}: chapters are {numbers}, expected {expected} (see the 10-chapter template)"
        )
    else:
        for (line_no, _, title), (_, words) in zip(h2, CHAPTERS):
            if not any(word in title for word in words):
                findings.append(
                    f"ERROR {path.name}:{line_no}: chapter `{title}` does not read as one of {words}"
                )

    current_chapter = ""
    in_fence = False
    for number, line in enumerate(lines, start=1):
        if line.strip().startswith("```"):
            in_fence = not in_fence
            continue
        if in_fence:
            continue
        h2_match = H2.match(line)
        if h2_match:
            current_chapter = h2_match.group(1)
            if DATE_OR_ROUND.search(h2_match.group(2)):
                findings.append(f"ERROR {path.name}:{number}: dated/review-round chapter title")
            continue
        if line.startswith("### "):
            match = H3.match(line)
            if not match:
                findings.append(f"ERROR {path.name}:{number}: subsection is not numbered")
            elif match.group(1) != current_chapter:
                findings.append(
                    f"ERROR {path.name}:{number}: subsection {match.group(1)}.{match.group(2)} "
                    f"is under chapter {current_chapter}"
                )

    for token, label in (("F", "feature"), ("C", "constraint"), ("R", "requirement"),
                         ("T", "test"), ("N", "note/caveat"), ("D", "rejected option")):
        if not re.search(rf"\b{token}\d+\b", text):
            findings.append(f"WARN  {path.name}: no `{token}#` {label} id")

    # R6: the two numbering forms the template uses, each checked as its own ascending sequence.
    findings.extend(out_of_order(path.name, text))
    # R7: the public-interface chapter names symbols, and a symbol that is not in the tree is drift.
    findings.extend(interface_names(path.name, lines))
    # R8: one ID, one definition site (a child subsection may elaborate its parent's index).
    findings.extend(duplicate_ids(path.name, text))
    # R9: an acceptance row's test citation resolves to a case the suite spells that way.
    findings.extend(test_citations(path.name, lines))
    return findings


DESIGN_POINT = re.compile(r"^(\d+)\.(\d+)\s+\*\*", re.MULTILINE)
H3_NUMBERED = re.compile(r"^###\s+(\d+)\.(\d+)(?:\.(\d+))?\s", re.MULTILINE)


def out_of_order(name: str, text: str) -> list[str]:
    """Returns the findings for numbered items that do not ascend (rule R6)."""
    findings: list[str] = []
    for label, pattern in (("subsection", H3_NUMBERED), ("design point", DESIGN_POINT)):
        seen: list[tuple[int, ...]] = []
        for match in pattern.finditer(text):
            seen.append(tuple(int(group) for group in match.groups() if group is not None))
            if len(seen) > 1 and seen[-1] < seen[-2]:
                line = text[: match.start()].count("\n") + 1
                previous = ".".join(str(part) for part in seen[-2])
                current = ".".join(str(part) for part in seen[-1])
                findings.append(
                    f"ERROR {name}:{line}: {label} {current} follows {previous} - numbered items ascend "
                    f"(move the block; keep the ids)"
                )
    return findings


ID_ROW = re.compile(r"^\|\s*`?([FCRTND]\d+)`?\s*\|")
H3_SECTION = re.compile(r"^###\s+(\d+\.\d+(?:\.\d+)?)(?:\.\d+)?\s")


def duplicate_ids(name: str, text: str) -> list[str]:
    """Returns the findings for a stable ID defined twice (rule R8)."""
    findings: list[str] = []
    section = "0"
    defined: dict[str, list[str]] = {}
    for line in text.splitlines():
        heading = H3_SECTION.match(line)
        if heading:
            section = heading.group(1)
            continue
        row = ID_ROW.match(line)
        if row:
            defined.setdefault(row.group(1), []).append(section)
    for identifier, sections in sorted(defined.items()):
        distinct = sorted(set(sections))
        for left, right in zip(distinct, distinct[1:]):
            if left == right or left.startswith(right + ".") or right.startswith(left + "."):
                continue
            findings.append(
                f"ERROR {name}: `{identifier}` is defined in both {left} and {right} - a stable id names ONE fact "
                f"(a new one takes the next free number, and a child subsection may only elaborate its parent)"
            )
            break
    return findings


def interface_names(name: str, lines: list[str]) -> list[str]:
    findings: list[str] = []
    names = code_names()
    in_chapter = False
    reported: set[str] = set()
    for number, line in enumerate(lines, start=1):
        heading = H2.match(line)
        if heading:
            in_chapter = heading.group(1) == "4"
            continue
        if not in_chapter or not line.startswith("|") or DRIFT_OK in line:
            continue
        cell = line.strip().strip("|").split("|", 1)[0].strip()
        if not cell or cell.startswith("---") or cell.startswith("Interface"):
            continue
        for span in BACKTICK.findall(cell):
            for part in span.split("/"):
                # `logicalName(...)` / `Class::member` / `a / b` are the three shapes the tables use.
                symbol = part.split("(")[0].split("::")[-1].strip()
                if not IDENTIFIER.fullmatch(symbol) or symbol in reported:
                    continue
                if symbol in names:
                    continue
                reported.add(symbol)
                findings.append(
                    f"ERROR {name}:{number}: public-interface name `{symbol}` appears nowhere in the tree"
                )
    return findings


# `Suite.Case`, or `Suite.Prefix*` for a citation that names a family of cases. The whole span has to
# be the citation, so a path (`appfw-dock-panels.md`) or a sentence inside backticks is not read.
TEST_CITATION = re.compile(r"([A-Z][A-Za-z0-9_]*)\.([A-Za-z_][A-Za-z0-9_]*)(\*?)")
# The status a page states in its own acceptance row when the case is not written yet.
PLANNED_TEST = re.compile(r"\bnot done\b|\bplanned\b|\bto be written\b", re.IGNORECASE)


def test_citations(name: str, lines: list[str]) -> list[str]:
    """Returns the findings for an acceptance row that names a test the suite does not have (rule R9)."""
    findings: list[str] = []
    names = code_names()
    in_chapter = False
    reported: set[str] = set()
    for number, line in enumerate(lines, start=1):
        heading = H2.match(line)
        if heading:
            in_chapter = heading.group(1) == "8"
            continue
        if not in_chapter or not line.startswith("|") or DRIFT_OK in line:
            continue
        # A row that states the test is not written yet is a claim about the work, not a citation of a
        # case: the graphics pages use that column, and failing them would punish the honest row.
        if PLANNED_TEST.search(line):
            continue
        for span in BACKTICK.findall(line):
            match = TEST_CITATION.fullmatch(span)
            if not match or span in reported:
                continue
            suite, case, wildcard = match.groups()
            # A suite the tree does not carry is not a claim this rule can decide: the whole citation
            # may be a test that is not written yet, which is the acceptance chapter's business.
            if suite not in names:
                continue
            if wildcard:
                resolved = any(known.startswith(case) for known in names)
            else:
                resolved = case in names
            if resolved:
                continue
            reported.add(span)
            findings.append(
                f"ERROR {name}:{number}: acceptance test `{span}` does not exist - name the case the "
                f"suite has (a renamed test left here points at nothing)"
            )
    return findings


def main() -> int:
    """Print every finding, then a summary. `--strict` turns warnings into failures."""
    strict = "--strict" in sys.argv[1:]
    findings: list[str] = []
    docs = design_docs()
    for doc in docs:
        findings.extend(check(doc))
    errors = [item for item in findings if item.startswith("ERROR")]
    warnings = [item for item in findings if item.startswith("WARN")]
    for item in findings:
        print(item)
    total = len(errors) + (len(warnings) if strict else 0)
    print(f"--- {len(errors)} error(s), {len(warnings)} warning(s), {len(docs)} design doc(s)")
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
