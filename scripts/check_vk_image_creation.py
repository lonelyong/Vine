#!/usr/bin/env python3
"""Fails when a `VkImage` or `VkImageView` is created anywhere but the one factory.

WHY THIS EXISTS. `detail::createImage` / `createImageView` (`ImageResource.hpp`) are the backend's whole image rule:
every image is born as a 2D optimal-tiling image in the barrier table's `Undefined` layout, bound into device-local
memory, and every partial failure leaves `image == VK_NULL_HANDLE` and an invalid `MemorySlice` (the bind failure
returns its slice and destroys the image). Before this gate the same create -> requirements -> allocate -> bind ->
view sequence was spelled in `TargetObjects`, `ContentImages` and `WindowTarget`, each with its own cleanup; a new
image kind had to copy the sequence and could miss one of those rules. A second `VkImageCreateInfo` or
`VkImageViewCreateInfo` is therefore a finding, not a style question.

What this gate does NOT check: `third_party/` (a vendored loader spells every entry point), tests (a test that
fabricates an image is measuring, not creating content), and other API families (each backend carries its own
factory and its own gate).

The one home and the scan set are named below. A scan that finds no file, or a factory that no longer mentions the
creation symbols, is itself a finding: a rename must not silence the gate.

The checks are textual and CODE-ONLY: comments are stripped with the buffer gate's own stripper, because the comments
are where the rules and VUIDs are explained and naming the symbol there is the point.

Usage: python3 scripts/check_vk_image_creation.py [--root <repository root>]
Exit status: 1 on findings, 0 when clean.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from check_vk_buffer_creation import code_lines
from check_vk_exposure import display, resolve_root

FACTORY = Path("src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/ImageResource.hpp")
SCAN_DIRS = (
    Path("src/plugins/gfx_backend_vk/include"),
    Path("src/plugins/gfx_backend_vk/src"),
)
CODE_SUFFIXES = (".hpp", ".h", ".cpp", ".inl")
PATTERN = re.compile(r"\bVkImageCreateInfo\b|\bvkCreateImage\b|\bVkImageViewCreateInfo\b|\bvkCreateImageView\b")
FACTORY_TOKENS = ("VkImageCreateInfo", "vkCreateImage", "VkImageViewCreateInfo", "vkCreateImageView")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=".")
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
    if not factory.is_file():
        print(f"{display(root, FACTORY)}: the image factory does not exist")
        print("  the one creation site moved or was renamed: update this check with the tree")
        return 1

    findings = 0
    for path in files:
        if path.resolve() == factory:
            continue
        for number, line in code_lines(path.read_text(encoding="utf-8", errors="replace")):
            if PATTERN.search(line) is None:
                continue
            print(f"{display(root, path)}:{number}: {line.strip()}")
            print("  image and image-view creation belong to the ONE factory (ImageResource.hpp")
            print("  detail::createImage / createImageView): a second site repeats the birth rules and cleanup")
            findings += 1

    factory_code = "\n".join(line for _, line in code_lines(factory.read_text(encoding="utf-8", errors="replace")))
    factory_mentions = sum(1 for line in factory_code.splitlines() if PATTERN.search(line))
    for token in FACTORY_TOKENS:
        if re.search(rf"\b{re.escape(token)}\b", factory_code) is None:
            print(f"{display(root, FACTORY)}: the factory no longer names `{token}`")
            print("  the creation moved or its entry point was renamed: this gate would cover nothing")
            findings += 1
    print(f"vk_image_creation: {findings} finding(s) - scanned {len(files)} file(s), {factory_mentions} mention(s) in the factory")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
