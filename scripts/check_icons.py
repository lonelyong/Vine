#!/usr/bin/env python3
"""Check that every command icon uses the repository's one icon palette.

An icon is not decoration: it is the same kind of thing as a button label, so a set of them has to read as ONE set.
The convention is stated once here and enforced on the files, because "look at the neighbours and copy them" is a rule
that drifts the first time an icon is drawn on another day - measured 2026-12-05, `merge.svg` and `frame.svg` were
drawn with a blue stroke (`#2a7ac9`) while fifteen neighbours used the grey one, and nothing failed.

The palette (every file under a `res/icons/` directory):

  * the root element is `<svg>` carrying `viewBox="0 0 24 24"`, `fill="none"`, `stroke="#555555"`,
    `stroke-width="1.8"`, `stroke-linecap="round"` and `stroke-linejoin="round"`;
  * the drawing is NOT wrapped in a `<g>`: the six attributes belong to the root, so a child cannot restate them;
  * a child MAY state its own `fill`/`stroke` for a detail (a filled dot, a dashed seam) - the rule is the root's
    palette, not the shape's.

Out of scope on purpose: the PLUGIN icon a module declares inline (`.cpp`, `VN_DECLARE_PLUGIN`) is an identity mark,
not a command's (`app_shell` green, `demo_plugin` orange, each installed product its own application mark), and the
product application icon under `src/apps/<id>/gui/res/app.qrc` is a full-colour identity tile, not a command glyph.

Usage: python scripts/check_icons.py [--root <dir>]
Exit code: 0 when every icon matches, 1 otherwise.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

VIEW_BOX = "0 0 24 24"
STROKE = "#555555"
STROKE_WIDTH = "1.8"
ROOT_ATTRIBUTES = {
    "viewBox": VIEW_BOX,
    "fill": "none",
    "stroke": STROKE,
    "stroke-width": STROKE_WIDTH,
    "stroke-linecap": "round",
    "stroke-linejoin": "round",
}

ATTRIBUTE = re.compile(r'([A-Za-z_:][-A-Za-z0-9_:.]*)\s*=\s*"([^"]*)"')
ROOT_TAG = re.compile(r"<svg\b([^>]*)>", re.IGNORECASE)


def icon_files(root: Path) -> list[Path]:
    """Every icon resource in the tree: a `.svg` under a `res/icons` directory."""
    return sorted(path for path in root.glob("src/**/res/icons/*.svg") if path.is_file())


def check(path: Path) -> list[str]:
    """Findings for one icon file (empty when it matches the palette)."""
    text = path.read_text(encoding="utf-8", errors="replace")
    match = ROOT_TAG.search(text)
    if match is None:
        return ["has no <svg> root element"]

    findings: list[str] = []
    attributes = dict(ATTRIBUTE.findall(match.group(1)))
    for name, expected in ROOT_ATTRIBUTES.items():
        actual = attributes.get(name)
        if actual is None:
            findings.append(f"the <svg> root does not state {name}=\"{expected}\"")
        elif actual != expected:
            findings.append(f"the <svg> root states {name}=\"{actual}\" (expected \"{expected}\")")

    # A `<g>` wrapper is how the attributes drift: the group carries the palette, and the root carries none of it.
    if re.search(r"<svg\b[^>]*>\s*<g\b", text, re.IGNORECASE):
        findings.append("wraps the drawing in a <g>; the root must carry the palette")
    return findings


def main() -> int:
    """Report every icon that leaves the palette; 0 when all of them match."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(Path(__file__).resolve().parent.parent))
    arguments = parser.parse_args()

    root = Path(arguments.root).resolve()
    files = icon_files(root)
    if not files:
        print(f"--- no icon files found under {root / 'src'}", file=sys.stderr)
        return 1

    failures = 0
    for path in files:
        for finding in check(path):
            print(f"{path.relative_to(root).as_posix()}: {finding}")
            failures += 1

    if failures:
        print(f"--- {failures} icon finding(s) in {len(files)} file(s)")
        return 1
    print(f"--- 0 icon finding(s) in {len(files)} file(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
