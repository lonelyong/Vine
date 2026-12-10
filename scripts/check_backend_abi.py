#!/usr/bin/env python3
"""Fails when the backend contract surface moves without a new ABI revision.

WHY THIS EXISTS. `VN_RENDER_BACKEND_ABI_VERSION` (`BackendAbi.hpp`) is the promise that a render backend module is
compiled against ONE SDK, and `RenderBackendRegistry::registerFactory` refuses a module that states another revision
before it calls into it. That gate catches a module the HOST does not know; it cannot catch the other direction - a
host whose contract moved while the number did not - because nothing in the tree remembers what the surface looked
like when the number was frozen.

MEASURED 2026-11-28 (review 34): `Capabilities::Limits` gained `max_target_extent` and `VN_RENDER_BACKEND_ABI_VERSION`
stayed 3u. `capabilities()` returns `Capabilities` BY VALUE, so a backend built against 3u is accepted by a 4u host,
writes the shorter struct into the host's return slot, and the host's `max_target_extent` reads whatever that memory
held - a garbage ceiling instead of a refusal. The rule was documented and the bump was forgotten; a rule a human
must remember at the moment of an unrelated edit is not enforced.

WHAT THIS GATE FREEZES. The CONTRACT SURFACE is the quoted-include closure of the headers a backend module implements
or reads by value (`SEEDS`): the interface classes whose vtables it fills (`RenderDevice`, `RenderFrameExecutor`,
`RenderBackend`, `PresentTarget`, `WindowPresentTarget`, `RenderBackendFactory`), the handshake (`BackendAbi`), and the
value types it is handed or returns (`Capabilities`, `FrameDescription`, `FrameReport`, `PrepareReport`, `Readback`,
`DeviceDesc`, `RenderBackendInfo`, `DrawItem`, `DrawState`'s keys, and everything those embed). The closure follows
`#include "..."` inside the SDK, so a new value header joins the frozen set without editing this script.

FROM EACH HEADER, what counts is what a module's compiled view depends on (`declarations`): class/struct/enum HEAD
lines (name, base list, underlying type), `virtual` declarations (vtable order and signatures), and DATA MEMBERS at
type scope (a member function is not layout; a `static` member is not layout). Comments are stripped first, so the
rule's own explanation never moves the hash. Enum BODIES are kept as one token, because an enumerator's value is part
of what a module compiled - reordering them is a break even though the layout is unchanged.

WHAT IT DOES NOT SEE. A data member whose declaration cannot be told apart from a method by text (a direct-initialiser
`T x(args);` is the one shape), and anything outside the SDK (a backend's own headers are that module's business).
This is a reminder at the right moment, not a proof: a human still decides whether the change is a break.

THE BASELINE (`scripts/backend_abi_baseline.txt`) is append-only history: one line per frozen revision,
`<version> <sha256>`. `--print-baseline` answers the line a move would append. An existing line is never edited - that
is what makes "the surface moved and the number moved with it" visible in the diff.

Usage: python3 scripts/check_backend_abi.py [--root <repository root>] [--print-baseline]
Exit status: 1 on findings, 0 when clean.
"""
from __future__ import annotations

import argparse
import hashlib
import re
import sys
from pathlib import Path

SDK = Path("src/viz/graphics/sdk/vine/graphics")
BASELINE = Path("scripts/backend_abi_baseline.txt")
SEEDS = (
    "BackendAbi.hpp",
    "RenderDevice.hpp",
    "RenderFrameExecutor.hpp",
    "RenderBackend.hpp",
    "RenderBackendRegistry.hpp",
    "PresentTarget.hpp",
    "WindowPresentTarget.hpp",
    "Capabilities.hpp",
    "Readback.hpp",
    "FrameDescription.hpp",
    "FrameReport.hpp",
    "PrepareReport.hpp",
    "DrawState.hpp",
    "DrawItem.hpp",
)
VERSION_RE = re.compile(r"#define\s+VN_RENDER_BACKEND_ABI_VERSION\s+(\d+)u")
ACCESS = ("public:", "private:", "protected:")
NOT_LAYOUT = ("using ", "friend ", "typedef ", "static ", "template ", "constexpr ")


def display(root: Path, path: Path) -> str:
    try:
        return str(path.relative_to(root))
    except ValueError:
        return str(path)


def strip_comments(text: str) -> str:
    """Removes // and /* */ comments, keeping newlines so declarations stay separable."""
    out: list[str] = []
    in_block = False
    for raw in text.splitlines():
        line = raw
        while line:
            if in_block:
                close = line.find("*/")
                if close < 0:
                    line = ""
                    break
                line = " " * (close + 2) + line[close + 2 :]
                in_block = False
                continue
            block = line.find("/*")
            slash = line.find("//")
            if slash >= 0 and (block < 0 or slash < block):
                line = line[:slash]
                break
            if block < 0:
                break
            in_block = True
            line = line[:block] + " " * 2 + line[block + 2 :]
        out.append(line)
    return "\n".join(out)


def closure(root: Path) -> dict[str, Path]:
    """The quoted-include closure of SEEDS inside the SDK directory."""
    found: dict[str, Path] = {}
    stack = list(SEEDS)
    while stack:
        name = stack.pop()
        if name in found:
            continue
        path = root / SDK / name
        found[name] = path
        if not path.is_file():
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for inc in re.findall(r'#include\s+"([^"]+)"', text):
            if inc not in found and (root / SDK / inc).is_file():
                stack.append(inc)
    return found


def strip_templates(text: str) -> str:
    """Replaces every <...> group with <> so a templated member type does not read as a call."""
    out: list[str] = []
    depth = 0
    for char in text:
        if char == "<":
            if depth == 0:
                out.append("<>")
            depth += 1
        elif char == ">":
            depth = max(0, depth - 1)
        elif depth == 0:
            out.append(char)
    return "".join(out)


def normalize(statement: str) -> str:
    return " ".join(statement.split())


def drop_access(statement: str) -> str:
    for prefix in ACCESS:
        if statement.startswith(prefix):
            return statement[len(prefix) :].strip()
    return statement


def is_member(statement: str) -> bool:
    """A data member is a statement at type scope that is not a function declaration."""
    bare = strip_templates(statement)
    open_paren = bare.find("(")
    if open_paren < 0:
        return True
    before = bare[:open_paren]
    # A braced initialiser is a member even when it CALLS something (`T x_{ make() };`): the parenthesis sits inside the
    # initialiser, not in a parameter list. Without this arm a field whose default value is a function call read as a
    # method and left the frozen surface, which is exactly the "field added at an unchanged revision" case 4u records
    # (`Buffer`'s and the three descriptions' lease cell are that shape).
    return "(*" in bare or "=" in before or "{" in before


def surface(root: Path) -> tuple[list[str], dict[str, int], list[str]]:
    """Answers the frozen tokens, per-header token counts and the missing headers."""
    tokens: list[str] = []
    counts: dict[str, int] = {}
    missing: list[str] = []
    headers = closure(root)
    for name in sorted(headers):
        path = headers[name]
        if not path.is_file():
            missing.append(name)
            continue
        text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
        scopes: list[str] = []
        buffer: list[str] = []
        kept = 0

        def keep(statement: str) -> None:
            nonlocal kept
            statement = normalize(statement)
            if statement:
                tokens.append(f"{name}: {statement}")
                kept += 1

        for raw in text.splitlines():
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            if line.startswith("}"):
                # A scope CLOSES only when the first character is the brace: a field whose initialiser ends the line
                # (`std::uint32_t samples{ 1 };`) starts with its type and is a declaration, not a close.
                body = normalize(" ".join(buffer))
                buffer = []
                if body and scopes and scopes[-1] == "enum":
                    keep(body)
                if scopes:
                    scopes.pop()
            elif line.endswith("{"):
                head = normalize(" ".join(buffer + [line]))
                buffer = []
                if "(" in strip_templates(head) and not head.lstrip().startswith(("virtual ", "[[nodiscard]] virtual")):
                    scopes.append("function")
                elif re.search(r"(^| )(class|struct|enum) ", head):
                    scopes.append("enum" if re.search(r"(^| )enum ", head) else "type")
                    keep(head)
                else:
                    scopes.append("other")
                if "virtual" in head and head.lstrip().startswith(("virtual ", "[[nodiscard]] virtual")):
                    keep(head)
            else:
                buffer.append(line)
                if line.endswith(";"):
                    statement = drop_access(normalize(" ".join(buffer)))
                    buffer = []
                    if "virtual" in statement:
                        keep(statement)
                    elif scopes and scopes[-1] == "type" and not statement.startswith(NOT_LAYOUT) and is_member(statement):
                        keep(statement)
        counts[name] = kept
    return tokens, counts, missing


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=".")
    parser.add_argument("--print-baseline", action="store_true")
    args = parser.parse_args()
    root = Path(args.root).resolve()

    header = root / SDK / "BackendAbi.hpp"
    if not header.is_file():
        print(f"{display(root, header)}: the ABI header is gone")
        print("  update this check with the tree: a rename must not silence the gate")
        return 1
    match = VERSION_RE.search(header.read_text(encoding="utf-8", errors="replace"))
    if match is None:
        print(f"{display(root, header)}: VN_RENDER_BACKEND_ABI_VERSION is not defined")
        print("  the gate cannot freeze a surface with no revision: restore the define")
        return 1
    version = int(match.group(1))

    tokens, counts, missing = surface(root)
    digest = hashlib.sha256("\n".join(tokens).encode("utf-8")).hexdigest()

    if args.print_baseline:
        print(f"{version} {digest}")
        return 0

    findings = 0
    for name in missing:
        print(f"{SDK / name}: a contract header does not exist")
        print("  it is part of the backend module's compiled view: restore it or remove it from the surface")
        findings += 1
    if not tokens:
        print("backend_abi: the contract surface is empty")
        print("  the headers moved or the extractor no longer recognises them: this check would cover nothing")
        findings += 1
    for seed in SEEDS:
        if counts.get(seed, 0) == 0:
            print(f"{SDK / seed}: no contract declaration was extracted")
            print("  the header still belongs to the compiled view: a parser that sees nothing would silently pass")
            findings += 1

    baseline_path = root / BASELINE
    if not baseline_path.is_file():
        print(f"{BASELINE}: the baseline does not exist")
        print(f"  create it with: python3 scripts/check_backend_abi.py --print-baseline")
        return 1
    entries: list[tuple[int, str]] = []
    for number, raw in enumerate(baseline_path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) != 2 or not parts[0].isdigit() or not re.fullmatch(r"[0-9a-f]{64}", parts[1]):
            print(f"{BASELINE}:{number}: not a frozen revision line")
            print("  the format is `<version> <sha256>`; comments start with #")
            findings += 1
            continue
        entries.append((int(parts[0]), parts[1]))
    if not entries:
        print(f"{BASELINE}: no frozen revision")
        print(f"  create it with: python3 scripts/check_backend_abi.py --print-baseline")
        return 1
    for earlier, later in zip(entries, entries[1:]):
        if later[0] <= earlier[0]:
            print(f"{BASELINE}: revision {later[0]} does not follow {earlier[0]}")
            print("  the history is append-only and ascending: a surface is frozen at a NEW revision")
            findings += 1

    frozen_version, frozen_digest = entries[-1]
    if frozen_version != version:
        print(f"backend_abi: BackendAbi.hpp states revision {version}u, the baseline froze {frozen_version}")
        print("  the batch that moves one moves both: bump the header and append the new surface line in the same")
        print("  change, or restore the header; never edit a frozen line")
        findings += 1
    if digest != frozen_digest:
        print("backend_abi: the contract surface changed at revision " f"{frozen_version}")
        print(f"  the backend module's compiled view is frozen at that revision: the surface hash is {digest}")
        print(f"  if a module built at {frozen_version} reads a different layout, vtable or signature, bump")
        print(f"  VN_RENDER_BACKEND_ABI_VERSION and append `{max(version, frozen_version) + 1} {digest}` to {BASELINE}")
        print("  if the change does not alter that view, restore the header - a code change to the contract surface")
        print("  is not comment-only, which is the one thing this gate lets pass untouched")
        findings += 1

    print(
        f"backend_abi: {findings} finding(s) - revision {version}u, {len(tokens)} declaration(s) "
        f"in {len(counts)} contract header(s)"
    )
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
