#!/usr/bin/env python3
"""check_thread_contracts.py — the public thread-contract vocabulary gate.

WHY THIS EXISTS. `.ai/design/graphics-threading.md` 2.23 defines one vocabulary for every
public thread-safety claim in the graphics SDK:

    THREAD [ANY-THREAD VALUE] / [ANY-THREAD LOCKED] / [ANY-THREAD WAIT] /
    [CONTENT THREAD] / [INTERVAL ENTRY] / [HOST SERIALIZED] / [BORROWED CALLBACK]

A public header states a type-level default and adds a method-level `THREAD` bullet only where
the method differs, waits, refuses or serializes. A bare "thread-safe" sentence says none of
those consequences, and a prose label outside the vocabulary invents an eighth meaning the
design page does not define. Both drift in one direction: the header sounds safe while the
caller cannot tell what must be serialized or what may block.

THE THREE RULES:

  1. No graphics SDK header carries a bare "thread-safe" / "thread safe" / "threadsafe"
     claim. State the consequence with a canonical `THREAD [<label>]` bullet instead.
  2. Every `THREAD [<label>]` tag uses one of the canonical labels. A dual tag such as
     `THREAD [ANY-THREAD VALUE] / [ANY-THREAD LOCKED]` validates both labels.
  3. Each header that publishes a cross-thread surface (CORE_HEADERS) carries at least one
     canonical `THREAD [...]` tag: the contract is stated, not left implicit.

Usage:
    python3 scripts/check_thread_contracts.py
    python3 scripts/check_thread_contracts.py --self-test
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER_DIR = ROOT / "src" / "viz" / "graphics" / "sdk" / "vine" / "graphics"

CANONICAL_LABELS = frozenset({
    "ANY-THREAD VALUE",
    "ANY-THREAD LOCKED",
    "ANY-THREAD WAIT",
    "CONTENT THREAD",
    "INTERVAL ENTRY",
    "HOST SERIALIZED",
    "BORROWED CALLBACK",
})

# The public headers whose surface is reachable from more than one thread (or whose callbacks run on a
# documented thread): each must state its contract with the canonical vocabulary.
CORE_HEADERS = frozenset({
    "Camera.hpp",
    "ContentId.hpp",
    "Diagnostics.hpp",
    "DiagnosticsHandle.hpp",
    "FrameUpdate.hpp",
    "Geometry.hpp",
    "Light.hpp",
    "Material.hpp",
    "MaterialInstance.hpp",
    "Node.hpp",
    "OutputRegistry.hpp",
    "PassChain.hpp",
    "PassRegistry.hpp",
    "PresentTarget.hpp",
    "RenderArea.hpp",
    "RenderBackend.hpp",
    "RenderDevice.hpp",
    "RenderEngine.hpp",
    "RenderFrameExecutor.hpp",
    "RenderPass.hpp",
    "RenderTarget.hpp",
    "ReportOnce.hpp",
    "ResizeParticipant.hpp",
    "Scene.hpp",
    "SceneSnapshotRef.hpp",
    "SceneView.hpp",
    "ShaderProgram.hpp",
    "Texture.hpp",
    "WindowPresentTarget.hpp",
})

BARE_CLAIM_RE = re.compile(r"thread[-\s]?safe", re.IGNORECASE)
# One `THREAD` followed by one or more bracketed labels (possibly joined by `/`).
TAG_RE = re.compile(r"\bTHREAD\s+((?:\[[^\]]+\](?:\s*/\s*)?)+)")
LABEL_RE = re.compile(r"\[([^\]]+)\]")


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def scan_text(name: str, text: str, require_tag: bool = False) -> list[str]:
    """Returns findings for one header (or synthetic text) under the three rules."""
    findings: list[str] = []
    for match in BARE_CLAIM_RE.finditer(text):
        line = line_of(text, match.start())
        snippet = text[text.rfind("\n", 0, match.start()) + 1 : text.find("\n", match.start())].strip()
        findings.append(
            f"{name}:{line}: bare thread-safety claim ({snippet[:100]}); state the consequence with a "
            f"canonical THREAD [<label>] bullet"
        )

    tags = 0
    for match in TAG_RE.finditer(text):
        labels = LABEL_RE.findall(match.group(1))
        if not labels:
            continue
        tags += len(labels)
        for label in labels:
            if label.strip() not in CANONICAL_LABELS:
                line = line_of(text, match.start())
                findings.append(
                    f"{name}:{line}: `{label}` is not a canonical THREAD label (use "
                    f"{' / '.join(sorted(CANONICAL_LABELS))})"
                )

    if require_tag and tags == 0:
        findings.append(f"{name}: no THREAD [<label>] tag; state the default/entry contract in the canonical vocabulary")
    return findings


SELF_TEST_CASES = [
    ("valid.hpp", "/**\n * - THREAD [ANY-THREAD VALUE]: copied under its lock.\n */\nclass A {};\n", True, []),
    (
        "dual.hpp",
        "/**\n * - THREAD [ANY-THREAD VALUE] / [ANY-THREAD LOCKED]: reads and writes.\n */\nclass A {};\n",
        True,
        [],
    ),
    (
        "bare.hpp",
        "/**\n * - This handle is thread-safe to hold.\n */\nclass A {};\n",
        True,
        ["bare thread-safety claim"],
    ),
    (
        "label.hpp",
        "/**\n * - THREAD [THREAD SAFE]: invented label.\n */\nclass A {};\n",
        True,
        ["is not a canonical THREAD label"],
    ),
    ("missing.hpp", "/**\n * @brief A handle with no contract.\n */\nclass A {};\n", True, ["no THREAD [<label>] tag"]),
]


def self_test() -> int:
    for name, text, require_tag, expected in SELF_TEST_CASES:
        findings = scan_text(name, text, require_tag)
        if expected:
            if not findings or not all(any(part in finding for finding in findings) for part in expected):
                print(f"self-test failed for {name}: expected {expected}, got {findings}")
                return 1
        elif findings:
            print(f"self-test failed for {name}: expected no finding, got {findings}")
            return 1
    print("thread-contract gate self-test: OK")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return self_test()

    findings: list[str] = []
    headers = sorted(HEADER_DIR.glob("*.hpp"))
    for header in headers:
        findings.extend(scan_text(header.name, header.read_text(encoding="utf-8"), header.name in CORE_HEADERS))

    for finding in findings:
        print(f"  {finding}")
    print(f"--- {len(findings)} thread-contract finding(s) in {len(headers)} header(s)")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
