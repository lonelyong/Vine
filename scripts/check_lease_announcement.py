#!/usr/bin/env python3
"""check_lease_announcement.py - a watched owner states its own end from the two places that make it true.

WHY THIS EXISTS. `vn::Lease<T>` answers "is the object I borrow still there" from a `detail::LeaseCell<T>` the owner
keeps (`base/core/sdk/vine/Lease.hpp`). The answer is only sound when the owner states it at the right PLACE in its
own lifetime: `announceAlive(this)` on a CONSTRUCTOR'S LAST LINE, so a constructor that refuses its arguments never
advertises an object no caller can name, and `announceDead()` as a DESTRUCTOR BODY'S FIRST STATEMENT, so a holder that
asks while the object is being destroyed reads "gone" instead of a half-destroyed object. The rule was a sentence in
`Lease.hpp` and four owners followed it while the framework's oldest one (`~RenderEngine`) did not - it announced after
`teardown()`, under a comment that claimed the opposite (measured 2026-12-10). Nothing could see that, because a
misplaced announcement is observable only from another thread holding a lease.

WHAT IT CHECKS, over every class under `src/` that declares a `LeaseCell<T>` member (the census below):

  RULE 1 - gone is the destructor body's FIRST statement, AND THE WHOLE OF IT. A body that states `announceDead()` states
           it before anything else, as one plain call; a guard or a loop around it is not the first act, and a guard
           whose condition is false states nothing at all while reading as if it did.
  RULE 2 - alive is the constructor body's LAST statement, again as one plain call. A body that states
           `announceAlive(...)` states it after every refusal, so a `throw` above it cannot leave a live cell over an
           object that never existed.
  RULE 3 - every watched owner has both. The census names a watched type; a type that mints a cell and never announces
           (or announces only one half) is a holder that can never learn the truth.

WHAT IT DOES NOT SEE. It is a text-level rule, not a compiler: a body whose statements are nested inside a block, a
call spelled through another function (`announce()`), or an owner whose cell is a local rather than a member. It reads
`src/` only - `tests/` states its own doubles on purpose - and it skips `Lease.hpp`, which declares the MECHANISM (a
cell held by the lease, not by a watched owner). A human still decides whether a deviation is the exception.

Usage:
    python3 scripts/check_lease_announcement.py [--root <repository root>]

Exit status: 1 on findings, 0 when clean.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

CENSUS_RE = re.compile(r"LeaseCell\s*<\s*([A-Za-z_][A-Za-z0-9_]*)")
SOURCE_SUFFIXES = {".hpp", ".h", ".cpp", ".cc", ".cxx"}


def strip_comments(text: str) -> str:
    """Blanks `//` and `/* */` comments, keeping newlines so offsets and line numbers stay where they were."""
    out: list[str] = []
    index = 0
    length = len(text)
    while index < length:
        char = text[index]
        if char == "/" and index + 1 < length and text[index + 1] == "/":
            while index < length and text[index] != "\n":
                out.append(" ")
                index += 1
        elif char == "/" and index + 1 < length and text[index + 1] == "*":
            while index < length and not (text[index] == "*" and index + 1 < length and text[index + 1] == "/"):
                out.append("\n" if text[index] == "\n" else " ")
                index += 1
            out.append("  ")
            index += 2
        elif char == '"':
            out.append(char)
            index += 1
            while index < length and text[index] != '"':
                if text[index] == "\\" and index + 1 < length:
                    out.append(text[index])
                    index += 1
                out.append(text[index] if text[index] != "\n" else "\n")
                index += 1
            if index < length:
                out.append(text[index])
                index += 1
        else:
            out.append(char)
            index += 1
    return "".join(out)


def function_bodies(text: str) -> list[tuple[str, str, int]]:
    """Yields (signature window, body, offset) for every `) { ... }` in @p text.

    The signature window is the text before the brace (bounded), which is how a census rule tells a destructor from a
    constructor without a parser.
    """
    bodies: list[tuple[str, str, int]] = []
    for match in re.finditer(r"\)\s*\{", text):
        open_brace = match.end() - 1
        depth = 0
        index = open_brace
        while index < len(text):
            if text[index] == "{":
                depth += 1
            elif text[index] == "}":
                depth -= 1
                if depth == 0:
                    break
            index += 1
        if depth != 0:
            continue
        bodies.append((text[max(0, open_brace - 2000) : open_brace], text[open_brace + 1 : index], open_brace))
    return bodies


def first_statement(body: str) -> str:
    """Returns the first `;`-terminated statement of @p body at brace depth 0 (whitespace collapsed)."""
    depth = 0
    start = 0
    for index, char in enumerate(body):
        if char in "{(":
            depth += 1
        elif char in "})":
            depth -= 1
        elif char == ";" and depth == 0:
            return " ".join(body[start:index].split())
    return " ".join(body.split())


def last_statement(body: str) -> str:
    """Returns the last `;`-terminated statement of @p body at brace depth 0 (whitespace collapsed)."""
    depth = 0
    end = len(body)
    for index in range(len(body) - 1, -1, -1):
        char = body[index]
        if char in "})":
            depth += 1
        elif char in "{(":
            depth -= 1
        elif char == ";" and depth == 0:
            end = index
            break
    start = body.rfind(";", 0, end)
    return " ".join(body[start + 1 : end].split())


def is_the_announcement(statement: str, call: str) -> bool:
    """Whether @p statement IS one call to @p call, whole: no compound statement around it, and it ends with the call."""
    # A GUARD IS NOT THE STATEMENT (measured 2026-12-10): `first_statement` reads up to the next depth-0 `;`, so
    # `if (cell != nullptr) { cell->announceDead(); } teardown();` used to answer "contains announceDead" - the text
    # did, the body's first act did not. A brace anywhere in the statement means it wraps something else.
    return "{" not in statement and re.search(rf"{re.escape(call)}\([^()]*\)$", statement) is not None


def scan(root: Path) -> tuple[list[str], list[str], set[str]]:
    """Walks `src/` once: returns the findings, the files read, and the watched owners the census found."""
    findings: list[str] = []
    files: list[Path] = sorted(path for path in (root / "src").rglob("*") if path.suffix in SOURCE_SUFFIXES)
    files = [path for path in files if path.name != "Lease.hpp"]  # the mechanism's own home holds a cell too
    owners: set[str] = set()
    seen_alive: set[str] = set()
    seen_dead: set[str] = set()
    for path in files:
        try:
            text = strip_comments(path.read_text(encoding="utf-8"))
        except (OSError, UnicodeDecodeError) as error:  # pragma: no cover - a tree this gate cannot read is a defect
            findings.append(f"{path.relative_to(root)}: cannot be read ({error})")
            continue
        for owner in CENSUS_RE.findall(text):
            owners.add(owner)
        for signature, body, _ in function_bodies(text):
            if "announceDead" in body:
                if not is_the_announcement(first_statement(body), "announceDead"):
                    findings.append(
                        f"{display(root, path)}: a destructor body does not state `announceDead()` first AND ALONE - "
                        "a holder that asks during the teardown reads a half-destroyed object"
                    )
                for owner in owners:
                    if re.search(rf"~\s*{re.escape(owner)}\s*\(", signature):
                        seen_dead.add(owner)
            if "announceAlive" in body:
                if not is_the_announcement(last_statement(body), "announceAlive"):
                    findings.append(
                        f"{display(root, path)}: a constructor body does not state `announceAlive(...)` last AND "
                        "ALONE - a refusal above it would advertise an object no caller can name"
                    )
                for owner in owners:
                    if re.search(rf"(?<![~\w]){re.escape(owner)}\s*\(", signature):
                        seen_alive.add(owner)
    for owner in sorted(owners):
        if owner not in seen_dead:
            findings.append(f"src/: {owner} mints a lease cell and states no `announceDead()` as a destructor's first statement")
        if owner not in seen_alive:
            findings.append(f"src/: {owner} mints a lease cell and states no `announceAlive(...)` as a constructor's last statement")
    return findings, [display(root, path) for path in files], owners


def display(root: Path, path: Path) -> str:
    try:
        return str(path.relative_to(root))
    except ValueError:
        return str(path)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    args = parser.parse_args()
    root = args.root.resolve()
    findings, files, owners = scan(root)
    if findings:
        for finding in findings:
            print(f"lease announcement: {finding}")
        print(f"lease-announcement: {len(findings)} finding(s) in {len(files)} source file(s)")
        return 1
    print(f"lease-announcement: {len(owners)} watched owner(s) in {len(files)} source file(s), every announcement placed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
