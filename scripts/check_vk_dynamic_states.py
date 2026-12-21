#!/usr/bin/env python3
"""Fails when the pipeline's declared dynamic states and the recorder's commands disagree.

`.ai/design/graphics-rendering.md` 2.8 states the rule this gate executes: the dynamic state a pipeline **declares**
(`ContentPrograms.cpp`'s `dynamic_states`) and the dynamic state the commands **write** (`vkCmdSet*` calls, all in
`ContentDraw::recordCallState`) must be two faces of ONE list - every state a command sets has to be declared, because
an undeclared `vkCmdSet*` is a validation error whose write is silently ignored (the pipeline keeps the create-info
baked value), and every declared state must be written, because a declaration nothing writes trusts a neutral
create-info default the draw meant to replace.

The two-backend era pinned the pair with `ContentPipelineTest.TheEditableHalfIsDeclaredDynamic` in `test_vsg`; that
suite went with the reference backend's retirement (`ADR-2026-11-23` D4), and `test_vk` cannot read a driver's
`VkPipelineDynamicStateCreateInfo` back. Before review 48 (2026-12-21) the gate did not exist: the rule was stated by
the design page and held only by the validation layer, which is an optional installation. This script reads both faces
from the tree instead - `vkCmdSet*` call sites across the plugin and the one declared array - so a new state written
without a declaration (or the reverse) turns the ctest red on every machine.

Scope: `src/plugins/gfx_backend_vk/**` (recursive). Comments are stripped before the command scan (`//` to end of
line), so the prose that names a `vkCmdSet*` does not count as a call.

Usage: python3 scripts/check_vk_dynamic_states.py [--root <repository root>]
Exit status: 1 on findings, 0 when clean.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# The root translation and the file scan are the gate corpus' own (`check_vk_exposure.py` documents why a drive path
# needs translating for a Cygwin/MSYS2 interpreter); one spelling of each, imported rather than forked.
from check_vk_exposure import DEFAULT_ROOT, display, files_under, resolve_root

PLUGIN = "src/plugins/gfx_backend_vk"
DECLARATION_FILE = f"{PLUGIN}/src/internal/ContentPrograms.cpp"

# The command → dynamic state map. The inverse of the one array `ContentPrograms.cpp` declares; a `vkCmdSet*` this
# table does not name is a finding, so a new state cannot enter the recorder without being classified here too.
COMMAND_STATES = {
    "vkCmdSetViewport": "VK_DYNAMIC_STATE_VIEWPORT",
    "vkCmdSetScissor": "VK_DYNAMIC_STATE_SCISSOR",
    "vkCmdSetLineWidth": "VK_DYNAMIC_STATE_LINE_WIDTH",
    "vkCmdSetDepthBias": "VK_DYNAMIC_STATE_DEPTH_BIAS",
    "vkCmdSetCullMode": "VK_DYNAMIC_STATE_CULL_MODE",
    "vkCmdSetFrontFace": "VK_DYNAMIC_STATE_FRONT_FACE",
    "vkCmdSetDepthTestEnable": "VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE",
    "vkCmdSetDepthWriteEnable": "VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE",
    "vkCmdSetDepthCompareOp": "VK_DYNAMIC_STATE_DEPTH_COMPARE_OP",
    "vkCmdSetPolygonModeEXT": "VK_DYNAMIC_STATE_POLYGON_MODE_EXT",
    "vkCmdSetColorBlendEnableEXT": "VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT",
    "vkCmdSetColorBlendEquationEXT": "VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT",
}

# The declared set the tree must still state. A missing one means the scan stopped reading the declaration (renamed,
# emptied), and the gate would then pass while checking nothing that matters - so the set is checked, not assumed.
EXPECTED_DECLARED = frozenset(COMMAND_STATES.values())

COMMAND_RE = re.compile(r"\b(vkCmdSet[A-Za-z0-9_]+)\s*\(")
DECLARATION_RE = re.compile(
    r"const\s+VkDynamicState\s+dynamic_states\s*\[\s*(\d+)\s*\]\s*\{(.*?)\}\s*;",
    re.DOTALL,
)
STATE_RE = re.compile(r"\bVK_DYNAMIC_STATE_[A-Z0-9_]+\b")
COUNT_RE = re.compile(r"\bdynamic\.dynamicStateCount\s*=\s*(\d+)U\s*;")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Checks that the pipeline's declared dynamic states and the recorder's vkCmdSet* calls are one "
        "list (.ai/design/graphics-rendering.md 2.8)."
    )
    parser.add_argument(
        "--root",
        default=str(DEFAULT_ROOT),
        help="Repository root (default: derived from this script's location).",
    )
    arguments = parser.parse_args()
    root = resolve_root(arguments.root)

    plugin = root / PLUGIN
    files = [path for path in files_under(plugin) if path.suffix in {".hpp", ".cpp", ".h"}] if plugin.is_dir() else []
    if not files:
        print(f"{PLUGIN}: nothing to scan (renamed or deleted)")
        print("  update this check with it: a rename must not silence the gate")
        return 1

    total = 0

    # 1. The WRITTEN face: every `vkCmdSet*` call in the plugin, mapped to the dynamic state it writes.
    written: set[str] = set()
    for path in files:
        relative = display(root, path)
        for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), start=1):
            code = line.split("//", 1)[0]
            for command in COMMAND_RE.findall(code):
                state = COMMAND_STATES.get(command)
                if state is None:
                    print(f"{relative}:{number}: {line.strip()}")
                    print(f"  `{command}` is not mapped to a VK_DYNAMIC_STATE_*: add it to COMMAND_STATES and declare it")
                    total += 1
                    continue
                written.add(state)

    # 2. The DECLARED face: the one array the pipeline builder hands `VkPipelineDynamicStateCreateInfo`.
    declaration_path = root / DECLARATION_FILE
    declared: set[str] = set()
    if not declaration_path.is_file():
        print(f"{DECLARATION_FILE}: missing (renamed or deleted)")
        print("  update this check with the declaration: a rename must not silence the gate")
        total += 1
    else:
        text = declaration_path.read_text(encoding="utf-8", errors="replace")
        declaration = DECLARATION_RE.search(text)
        if declaration is None:
            print(f"{DECLARATION_FILE}: no `const VkDynamicState dynamic_states[...]{ ... };` declaration found")
            print("  a pipeline that declares its dynamic list another way needs a gate that reads that way")
            total += 1
        else:
            bound = int(declaration.group(1))
            declared = set(STATE_RE.findall(declaration.group(2)))
            if len(declared) != bound:
                print(f"{DECLARATION_FILE}: `dynamic_states[{bound}]` lists {len(declared)} distinct state(s)")
                print("  the array bound and its entries must state the same count")
                total += 1
            count = COUNT_RE.search(text)
            if count is None:
                print(f"{DECLARATION_FILE}: no `dynamic.dynamicStateCount = <n>U;` assignment found")
                print("  a pipeline whose count comes from elsewhere needs a gate that reads that too")
                total += 1
            elif int(count.group(1)) != len(declared):
                print(f"{DECLARATION_FILE}: `dynamicStateCount = {count.group(1)}U` but the array lists {len(declared)} state(s)")
                print("  the count the driver reads must equal the list it reads it from")
                total += 1

    missing_declared = sorted(written - declared)
    for state in missing_declared:
        commands = ", ".join(sorted(command for command, mapped in COMMAND_STATES.items() if mapped == state))
        print(f"{state}: written by {commands} but not declared by the pipeline")
        print("  a state the pipeline does not declare is a validation error and the write is ignored")
        total += 1
    unwritten_declared = sorted(declared - written)
    for state in unwritten_declared:
        print(f"{state}: declared by the pipeline but no vkCmdSet* call writes it")
        print("  a declared state nothing writes trusts the create-info default the draw meant to replace")
        total += 1

    missing_expected = sorted(EXPECTED_DECLARED - declared)
    unexpected = sorted(declared - EXPECTED_DECLARED)
    for state in missing_expected:
        print(f"{state}: no longer declared")
        print("  update this check with the list: the pipeline's declared set moving must not silence the gate")
    total += len(missing_expected)
    for state in unexpected:
        print(f"{state}: declared but not in the gate's expected list")
        print("  update this check with the list: a new dynamic state is a deliberate decision")
    total += len(unexpected)

    print(f"vk_dynamic_states: {total} finding(s) - wrote {len(written)} command state(s), declared {len(declared)} state(s)")
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
