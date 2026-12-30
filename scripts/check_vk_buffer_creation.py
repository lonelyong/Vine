#!/usr/bin/env python3
"""Fails when a `VkBuffer` is created anywhere but the one factory.

WHY THIS EXISTS. `detail::createHostBuffer` (`HostBuffer.hpp`) is the backend's whole buffer rule: the device's
`maxBufferSize` and the zero-size rule (`VUID-VkBufferCreateInfo-size-06409` / `-00912`) are applied there, before
`vkCreateBuffer` is called, and every stream, staging buffer, uniform ring and readback goes through it. Before review
33 the rule was spelled three times - the factory, a verbatim copy in `ContentImages`, and an inline sequence in
`ReadbackStaging` - which is exactly how a rule gets added to one path and silently missed by another (the copy is what
would have kept both size ceilings). A second `VkBufferCreateInfo` is therefore a finding, not a style question: it is
a creation that does NOT ask the device what a buffer may be.

What this gate does NOT check: `third_party/` (a vendored loader spells every entry point), tests (a test that
fabricates a buffer is measuring, not creating content), and other API families (each backend carries its own factory
and its own gate).

The one home and the scan set are named below. A scan that finds no file, or a factory that no longer mentions the
symbols, is itself a finding: a rename must not silence the gate.

The checks are textual and CODE-ONLY: comments are stripped before the match, because a comment is where the RULE is
explained (the VUIDs, the ceiling) and naming the symbol there is the point. A call, a declaration or a type in code
is what this gate forbids.

Usage: python3 scripts/check_vk_buffer_creation.py [--root <repository root>]
Exit status: 1 on findings, 0 when clean.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from check_vk_exposure import DEFAULT_ROOT, display, resolve_root

FACTORY = Path("src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/HostBuffer.hpp")
SCAN_DIRS = (
    Path("src/plugins/gfx_backend_vk/include"),
    Path("src/plugins/gfx_backend_vk/src"),
)
CODE_SUFFIXES = (".hpp", ".h", ".cpp", ".inl")
PATTERN = re.compile(r"\bVkBufferCreateInfo\b|\bvkCreateBuffer\b")


def code_lines(text: str) -> list[tuple[int, str]]:
    """Yields (line number, line with comments removed).

    A block comment may open and close on different lines, so the strip is a small state machine; `//` ends the line.
    String literals are left alone: naming a Vulkan entry point in a diagnostic SENTENCE is prose too, but no rule here
    has needed to allow that yet - and a gate that guessed at strings would stop seeing a call written beside one.
    """
    out: list[tuple[int, str]] = []
    in_block = False
    for number, raw in enumerate(text.splitlines(), 1):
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
        out.append((number, line))
    return out


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--root",
        default=str(DEFAULT_ROOT),
        help="Repository root (default: derived from this script's location).",
    )
    args = parser.parse_args()
    root = resolve_root(args.root)

    files: list[Path] = []
    for directory in SCAN_DIRS:
        base = root / directory
        if base.is_dir():
            files.extend(path for path in sorted(base.rglob("*")) if path.is_file() and path.suffix in CODE_SUFFIXES)
    if not files:
        print(f"{SCAN_DIRS[0]}: nothing to scan (renamed or deleted)")
        print("  update this check with the tree: a rename must not silence the gate")
        return 1

    factory = (root / FACTORY).resolve()
    findings = 0
    factory_mentions = 0
    for path in files:
        for number, line in code_lines(path.read_text(encoding="utf-8", errors="replace")):
            if PATTERN.search(line) is None:
                continue
            if path.resolve() == factory:
                factory_mentions += 1
                continue
            print(f"{display(root, path)}:{number}: {line.strip()}")
            print("  a VkBuffer is created by the ONE factory (HostBuffer.hpp detail::createHostBuffer): a second")
            print("  creation site does not ask the device what a buffer may be (maxBufferSize, size > 0)")
            findings += 1

    if factory_mentions == 0:
        print(f"{FACTORY}: no buffer creation left in the factory")
        print("  the one creation site moved or was renamed: this check would silently cover nothing")
        findings += 1

    print(f"vk_buffer_creation: {findings} finding(s) - scanned {len(files)} file(s), {factory_mentions} mention(s) in the factory")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
