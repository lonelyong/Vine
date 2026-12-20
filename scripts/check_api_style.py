#!/usr/bin/env python3
"""check_api_style.py — the graphics/appfw public API style gate.

WHY THIS EXISTS. `.ai/research/graphics-2026-11-11-next-api.md` audits the API
set and finds the same concept said twice (P1 `PassDesc` + `RenderPass`, P3 four
spellings of a pass' target, P25 six suffixes for one kind of thing, P27 three
error vocabularies). Those are not one-off mistakes: without a machine check they
come back one header at a time, and every review re-argues them from taste.

THE FIVE RULES (all pure text, all cheap):

  A. A VALUE must not be mutable: a type whose name ends with Desc / Options /
     Settings / Info / Config / Params is a description crossing a boundary, so
     it may have no `set*` method and no `std::function` member (a value that
     cannot be copied, compared or diffed is not a value).
  B. `getXxx` is not a property accessor: Qt-style accessors are spelled
     `xxx()`, and an imperative "ask the user for a value" is a verb, not a
     getter. New `get[A-Z]` names in the SDK are refused.
  C. One error vocabulary: `bool` AND an out-parameter result enum in one
     declaration is two answers to one question.
  D. A `XxxBuilder` produces a value: it must have `build()` returning by value.
  E. A per-type pointer alias is not an ownership spelling: `using FooPtr = sptr<Foo>;`
     (or `rptr` / `wptr` / `std::shared_ptr` / `std::weak_ptr`) shortens the template name
     while hiding which handle it is (`UserIOPtr` was a `rptr`, `BasisPtr` a const
     `std::shared_ptr`). A public signature spells the handle itself (see the ownership
     vocabulary in graphics_global.hpp). Unlike A-D, rule E is an ownership-vocabulary rule
     and applies to every public SDK header under `src/**/sdk`, not only the graphics SDK.

DEPRECATED SHIMS ARE NOT NEW API. A declaration carrying `[[deprecated` is a
compatibility shim the compiler itself marks for removal; flagging it would force
every caller to migrate in the same commit as the API change, which is the
opposite of what the marker is for. Rules B and C therefore skip such
declarations (the two a shim can trip); A and D judge a TYPE, whose deprecation
is a different decision. The shim still has to be deleted one release later - the
departure is the batch that removes it, not a line in BASELINE.

BASELINE. Today's tree has known findings (they are the audit's P2 / P27 / P30).
They are listed here so the gate is GREEN today and RED on the next violation —
which is the whole point: the batch that fixes them removes its line.

Usage:
    python3 scripts/check_api_style.py            # check (exit 1 on a new finding)
    python3 scripts/check_api_style.py --list     # check and list every finding
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# The audit covers the graphics SDK. appfw's UserIO prompts are `ask*Async` now (plugin ABI 36u): a member that asks
# the user is a command and takes a verb. Its ConfigManager accessors keep the `get*` spelling for a documented reason
# (the bare type names are keywords, and the getter/setter pair shares the key parameter); widening the gate there would
# still fail for that deviation, so appfw stays out of this proposal's scope.
DIRS = [ROOT / "src" / "viz" / "graphics" / "sdk" / "vine" / "graphics"]

VALUE_SUFFIXES = ("Desc", "Options", "Settings", "Info", "Config", "Params")

TYPE_RE = re.compile(r"\b(?:struct|class)\s+(?:VN_\w+_API\s+)?(\w+)")
SETTER_RE = re.compile(r"\bvoid\s+(set[A-Z]\w*)\s*\(")
FUNCTION_RE = re.compile(r"std::function\s*<")
GETTER_RE = re.compile(r"\b(get[A-Z]\w*)\s*\(")
BOOL_OUT_RE = re.compile(r"\bbool\s+\w+\s*\([^;{}]*\b(\w+Result)\s*\*\s*\w+")
BUILD_RE = re.compile(r"\b(\w+)\s*\(")
PTR_ALIAS_RE = re.compile(
    r"^[ \t]*using\s+(\w+Ptr)\s*=\s*(?:(?:std::)?(?:shared|weak|intrusive)_ptr|sptr|wptr|rptr)\s*<",
    re.MULTILINE,
)

# Known findings today (file name, symbol, rule). Each line belongs to a batch of
# the audit's §10; the batch removes it.
BASELINE = {
    ("PassDesc.hpp", "std::function", "A"),        # P2: `before_draw` inside a value; batch A deletes it
}


def body_of(text: str, start: int) -> str:
    """Returns the brace-matched body of the type declaration starting at `start`."""
    open_at = text.find("{", start)
    if open_at < 0:
        return ""
    depth = 0
    for index in range(open_at, len(text)):
        char = text[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return text[open_at : index + 1]
    return text[open_at:]


DEPRECATED_MARKER = "[[deprecated"


def deprecated_at(text: str, position: int) -> bool:
    """Whether the declaration at @p position is a deprecated shim (see the module docstring)."""
    return any(DEPRECATED_MARKER in line for line in text[:position].splitlines()[-3:])


def scan(path: Path) -> list[tuple[str, str, int, str]]:
    """Returns (file, symbol, line, rule) findings for one header."""
    text = path.read_text(encoding="utf-8")
    findings: list[tuple[str, str, int, str]] = []

    for match in TYPE_RE.finditer(text):
        name = match.group(1)
        body = body_of(text, match.end())
        if not body:
            continue
        line = text.count("\n", 0, match.start()) + 1
        if name.endswith(VALUE_SUFFIXES):
            for setter in SETTER_RE.finditer(body):
                findings.append((path.name, setter.group(1), line, "A"))
            if FUNCTION_RE.search(body):
                findings.append((path.name, "std::function", line, "A"))
        if name.endswith("Builder"):
            if not re.search(r"\bbuild\s*\(", body):
                findings.append((path.name, name, line, "D"))

    for match in GETTER_RE.finditer(text):
        if deprecated_at(text, match.start()):
            continue
        line = text.count("\n", 0, match.start()) + 1
        findings.append((path.name, match.group(1), line, "B"))

    for match in BOOL_OUT_RE.finditer(text):
        if deprecated_at(text, match.start()):
            continue
        line = text.count("\n", 0, match.start()) + 1
        findings.append((path.name, match.group(1), line, "C"))

    findings.extend(scan_pointer_aliases(path))

    return findings


def scan_pointer_aliases(path: Path) -> list[tuple[str, str, int, str]]:
    """Returns the rule-E findings (per-type pointer aliases) for one header."""
    text = path.read_text(encoding="utf-8")
    findings: list[tuple[str, str, int, str]] = []
    for match in PTR_ALIAS_RE.finditer(text):
        line = text.count("\n", 0, match.start()) + 1
        findings.append((path.name, match.group(1), line, "E"))
    return findings


def main() -> int:
    show_all = "--list" in sys.argv[1:]
    graphics_headers = {p for directory in DIRS if directory.exists() for p in directory.glob("*.hpp")}
    sdk_headers = {
        p
        for directory in (ROOT / "src").glob("**/sdk")
        if directory.is_dir()
        for p in directory.rglob("*.hpp")
    }
    headers = sorted(graphics_headers | sdk_headers)

    findings: list[tuple[str, str, int, str]] = []
    for header in sorted(graphics_headers):
        findings.extend(scan(header))
    for header in sorted(sdk_headers - graphics_headers):
        findings.extend(scan_pointer_aliases(header))

    new: list[tuple[str, str, int, str]] = []
    known = 0
    for finding in findings:
        file, symbol, line, rule = finding
        if (file, symbol, rule) in BASELINE:
            known += 1
            if show_all:
                print(f"  baseline  {file}:{line}  {symbol}  (rule {rule})")
        else:
            new.append(finding)
            print(f"  NEW       {file}:{line}  {symbol}  (rule {rule})")

    print(f"--- {len(new)} new, {known} baseline, {len(headers)} header(s)")
    return 1 if new else 0


if __name__ == "__main__":
    sys.exit(main())
