#!/usr/bin/env python3
"""Fails when a `VkPhysicalDeviceLimits` field is consumed outside the session bring-up.

WHY THIS EXISTS. `.ai/design/vk-backend.md` 2.27 makes the census a rule: "every `VkPhysicalDeviceLimits` field this
backend consumes is read in `DeviceCore::open()` ... `properties.limits.` appears in `DeviceLifecycle.cpp` and
nowhere else". The rule is what makes "the backend never compares against a limit it forgot to read" a property
instead of a habit: a limit asked at a call site is a second place the device is asked, and the two answers can
disagree. Measured 2026-12-03 (review 42 F2): `maxSamplerLodBias` and `maxSamplerAllocationCount` were CONSUMED -
`mipLodBias` reached `vkCreateSampler` unclamped and the sampler table grew without a cap - and nothing read either
field, so the census sentence was false without a finding. A rule a human must remember at the moment of an unrelated
edit is not enforced; this script is the enforcement point that sentence names.

WHAT IT CHECKS. Every `properties.limits.` reference in the plugin's sources must sit in
`src/plugins/gfx_backend_vk/src/internal/DeviceLifecycle.cpp`, the one TU that holds `bool DeviceCore::open()` (the
session bring-up, plan §2.2; its `close()` is the other function in the TU). A reference anywhere else is reported
with its file and line. The file's anchor is checked against the comment-masked text, so a rename or a deleted TU
reports the stale gate instead of passing silently - the same rule `check_include_hygiene.py` follows for a renamed
scan target.

WHAT IT DOES NOT SEE. It matches the design point's own spelling (`properties.limits.`), so the bring-up's alias of
the properties must keep that name - a rename is reported as a missing anchor only if the function moves with it, and
a second variable holding the same struct is not reported. A limit read in `open` and then not forwarded is not a
finding here (that is what the design point's bullets and tests cover). It is a textual gate at the right moment, not
a proof: a human still decides whether a newly read field needs a `Capabilities::Limits` entry and a clamp.

Usage: python3 scripts/check_vk_limits.py [--root <repository root>]
Exit status: 1 on findings, 0 when clean.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

DEFAULT_ROOT = Path(__file__).resolve().parent.parent

PLUGIN = "src/plugins/gfx_backend_vk"
DEVICE_SOURCE = "src/plugins/gfx_backend_vk/src/internal/DeviceLifecycle.cpp"
OPEN_RE = re.compile(r"\bbool\s+DeviceCore::open\s*\(\s*\)")
# EXACTLY THE SPELLING THE DESIGN POINT STATES (`properties.limits.`): `caps.limits.` and `TargetTable::Limits` are
# answers this backend FORWARDS, not the device being asked, and matching `.limits.` would report every one of them.
LIMITS_RE = re.compile(r"\bproperties\.limits\.([A-Za-z_][A-Za-z0-9_]*)")


def resolve_root(raw: str) -> Path:
    """Turns `--root` into a directory, translating a drive path for a POSIX-emulation interpreter."""
    root = Path(raw)
    if root.exists():
        return root.resolve()
    translated = re.sub(r"^([A-Za-z]):[/\\]", lambda match: f"/mnt/{match.group(1).lower()}/", raw)
    return Path(translated).resolve()


def display(root: Path, path: Path) -> str:
    try:
        return str(path.relative_to(root))
    except ValueError:
        return str(path)


def files_under(directory: Path) -> list[Path]:
    return sorted(path for path in directory.rglob("*") if path.suffix in (".hpp", ".cpp"))


def mask_comments_and_strings(text: str) -> str:
    """Blanks out comments and literals so the `bool DeviceCore::open()` anchor is searched in code only."""
    out = list(text)
    index = 0
    length = len(text)
    while index < length:
        char = text[index]
        if char == "/" and index + 1 < length and text[index + 1] == "/":
            end = text.find("\n", index)
            end = length if end < 0 else end
            for position in range(index, end):
                out[position] = " "
            index = end
        elif char == "/" and index + 1 < length and text[index + 1] == "*":
            end = text.find("*/", index + 2)
            end = length if end < 0 else end + 2
            for position in range(index, end):
                if out[position] != "\n":
                    out[position] = " "
            index = end
        elif char in ('"', "'"):
            quote = char
            index += 1
            while index < length:
                if text[index] == "\\":
                    index += 2
                    continue
                if text[index] == quote:
                    index += 1
                    break
                if out[index] != "\n":
                    out[index] = " "
                index += 1
        else:
            index += 1
    return "".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description="Fails when a device limit is consumed outside the session bring-up.")
    parser.add_argument("--root", default=str(DEFAULT_ROOT))
    arguments = parser.parse_args()
    root = resolve_root(arguments.root)

    plugin = root / PLUGIN
    source = root / DEVICE_SOURCE
    if not plugin.is_dir() or not source.is_file():
        print(f"{PLUGIN}: nothing to scan (renamed or deleted)")
        print("  update this gate with it: a rename must not silence the rule")
        return 1

    text = source.read_text(encoding="utf-8")
    if OPEN_RE.search(mask_comments_and_strings(text)) is None:
        print(f"{DEVICE_SOURCE}: `bool DeviceCore::open()` not found")
        print("  update this gate with it: a rename must not silence the rule")
        return 1

    findings = 0
    census: list[str] = []
    for path in files_under(plugin):
        for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
            for match in LIMITS_RE.finditer(line):
                if path == source:
                    census.append(match.group(1))
                    continue
                findings += 1
                print(f"{display(root, path)}:{number}: reads `properties.limits.{match.group(1)}` outside DeviceCore::open()")
                print(f"  read it once in `DeviceCore::open()` (DeviceLifecycle.cpp) and hand it on (vk-backend.md 2.27):")
                print(f"  a limit asked at a call site is a second answer to the same question, and nothing compares the two")

    unique = sorted(set(census))
    print(
        f"vk_limits: {findings} finding(s) - {len(unique)} field(s) read in DeviceCore::open()"
        + (f": {', '.join(unique)}" if unique else "")
    )
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
