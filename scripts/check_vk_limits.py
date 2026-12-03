#!/usr/bin/env python3
"""Fails when a `VkPhysicalDeviceLimits` field is consumed outside `Device::initialize`.

WHY THIS EXISTS. `.ai/design/vk-backend.md` 2.27 makes the census a rule: "every `VkPhysicalDeviceLimits` field this
backend consumes is read in `Device::initialize` ... `properties.limits.` appears in that function and nowhere else".
The rule is what makes "the backend never compares against a limit it forgot to read" a property instead of a habit:
a limit asked at a call site is a second place the device is asked, and the two answers can disagree. Measured
2026-12-03 (review 42 F2): `maxSamplerLodBias` and `maxSamplerAllocationCount` were CONSUMED - `mipLodBias` reached
`vkCreateSampler` unclamped and the sampler table grew without a cap - and nothing read either field, so the census
sentence was false without a finding. A rule a human must remember at the moment of an unrelated edit is not
enforced; this script is the enforcement point that sentence names.

WHAT IT CHECKS. Every `properties.limits.` reference in the plugin's sources must sit inside the body of `bool
Device::initialize()` in `src/plugins/gfx_backend_vk/src/internal/Device.cpp`. A reference anywhere else is reported
with its file and line. The body's line range is found by brace matching that skips comments and string literals, so a
`}` in a sentence cannot end the function early. If the function (or the file) is renamed, the script reports it
instead of passing silently - the same rule `check_include_hygiene.py` follows for a renamed scan target.

WHAT IT DOES NOT SEE. It matches the design point's own spelling (`properties.limits.`), so the device-properties
variable must keep that name - a rename is reported as a missing anchor only if the function moves with it, and a
second variable holding the same struct is not reported. A limit read in `initialize` and then not forwarded is not a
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
DEVICE_SOURCE = "src/plugins/gfx_backend_vk/src/internal/Device.cpp"
INITIALIZE_RE = re.compile(r"\bbool\s+Device::initialize\s*\(\s*\)")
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
    """Blanks out comments and literals, keeping every offset and newline so brace matching stays honest."""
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


def function_body(source: Path) -> tuple[int, int] | None:
    """The inclusive line range of `bool Device::initialize()`'s body, or None when the anchor is missing."""
    text = source.read_text(encoding="utf-8")
    masked = mask_comments_and_strings(text)
    match = INITIALIZE_RE.search(masked)
    if match is None:
        return None
    opening = masked.find("{", match.end())
    if opening < 0:
        return None
    depth = 0
    index = opening
    while index < len(masked):
        if masked[index] == "{":
            depth += 1
        elif masked[index] == "}":
            depth -= 1
            if depth == 0:
                first = text.count("\n", 0, opening) + 1
                last = text.count("\n", 0, index) + 1
                return first, last
        index += 1
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description="Fails when a device limit is consumed outside Device::initialize.")
    parser.add_argument("--root", default=str(DEFAULT_ROOT))
    arguments = parser.parse_args()
    root = resolve_root(arguments.root)

    plugin = root / PLUGIN
    source = root / DEVICE_SOURCE
    if not plugin.is_dir() or not source.is_file():
        print(f"{PLUGIN}: nothing to scan (renamed or deleted)")
        print("  update this gate with it: a rename must not silence the rule")
        return 1

    body = function_body(source)
    if body is None:
        print(f"{DEVICE_SOURCE}: `bool Device::initialize()` not found")
        print("  update this gate with it: a rename must not silence the rule")
        return 1
    first_line, last_line = body

    findings = 0
    census: list[str] = []
    for path in files_under(plugin):
        for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
            for match in LIMITS_RE.finditer(line):
                if path == source and first_line <= number <= last_line:
                    census.append(match.group(1))
                    continue
                findings += 1
                print(f"{display(root, path)}:{number}: reads `properties.limits.{match.group(1)}` outside Device::initialize")
                print(f"  read it once in `Device::initialize` and hand it on (vk-backend.md 2.27): a limit asked at a")
                print(f"  call site is a second answer to the same question, and nothing compares the two")

    unique = sorted(set(census))
    print(
        f"vk_limits: {findings} finding(s) - {len(unique)} field(s) read in Device::initialize"
        + (f": {', '.join(unique)}" if unique else "")
    )
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
