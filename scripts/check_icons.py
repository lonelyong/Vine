#!/usr/bin/env python3
"""Check the repository's icon rules: the one command-icon palette and the one application-mark tile family.

An icon is not decoration: it is the same kind of thing as a button label, so a set of them has to read as ONE set.
The convention is stated once here and enforced on the files, because "look at the neighbours and copy them" is a rule
that drifts the first time an icon is drawn on another day - measured 2026-12-05, `merge.svg` and `frame.svg` were
drawn with a blue stroke (`#2a7ac9`) while fifteen neighbours used the grey one, and nothing failed.

Two families, two rules:

1. COMMAND ICONS (every `.svg` under a `res/icons/` directory):
   * the root element is `<svg>` carrying `viewBox="0 0 24 24"`, `fill="none"`, `stroke="#555555"`,
     `stroke-width="1.8"`, `stroke-linecap="round"` and `stroke-linejoin="round"`;
   * the drawing is NOT wrapped in a `<g>`: the six attributes belong to the root, so a child cannot restate them;
   * a child MAY state its own `fill`/`stroke` for a detail (a filled dot, a dashed seam) - the rule is the root's
     palette, not the shape's.

2. APPLICATION MARKS (the identity tiles: `src/apps/<id>/gui/res/<id>.svg` + `<id>-dark.svg`, and the framework's
   own `src/fw/appfw/res/marks/app-mark.svg` + `app-mark-dark.svg`):
   * the root element is `<svg>` with `viewBox="0 0 256 256"`;
   * every tile shares the same construction: a rounded-square tile `<rect x="10" y="10" width="236" height="236"
     rx="54">` filled with a diagonal `<linearGradient>`, and an inner rim `<rect x="12.5" y="12.5" width="231"
     height="231" rx="51.5" fill="none">` with a stroke - so the products read as one family even though each glyph,
     colour and dark-tile variant is its own;
   * a product's primary mark has a dark-surface variant beside it (`<id>-dark.svg`), its GUI front end's `app.qrc`
     declares both aliases under the `/app` prefix, and `app.rc` embeds the matching Windows icon `<id>.ico`;
   * the dark variant draws the SAME glyph as its primary mark: every `<path d>` and `<circle cx/cy/r>` matches in
     document order, so the pair swaps the tile surface only and the two never drift into two drawings;
   * the `.ico` is generated from the same SVG with `tools/vnicon` and must carry the standard size set
     (16, 20, 24, 32, 40, 48, 64, 128, 256): the 256 px entry PNG-compressed, every smaller entry a 32-bit BI_RGB DIB
     of the matching dimensions.

Out of scope on purpose: the PLUGIN icon a module declares inline (`.cpp`, `VN_DECLARE_PLUGIN`) is an identity mark;
for a product's content plugin it is the generated copy of the product mark (`vn_product_mark_header()`), so there is
no second hand-written copy to check.

Usage: python scripts/check_icons.py [--root <dir>]
Exit code: 0 when every icon matches, 1 otherwise.
"""

from __future__ import annotations

import argparse
import re
import struct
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

# The application-mark tile family: one tile geometry, one rim geometry, one gradient direction.
MARK_VIEW_BOX = "0 0 256 256"
MARK_TILE = {"x": "10", "y": "10", "width": "236", "height": "236", "rx": "54"}
MARK_RIM = {"x": "12.5", "y": "12.5", "width": "231", "height": "231", "rx": "51.5", "fill": "none"}

# The standard Windows icon size set a product's executable icon carries (see tools/vnicon).
MARK_ICO_SIZES = frozenset((16, 20, 24, 32, 40, 48, 64, 128, 256))
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"

ATTRIBUTE = re.compile(r'([A-Za-z_:][-A-Za-z0-9_:.]*)\s*=\s*"([^"]*)"')
ROOT_TAG = re.compile(r"<svg\b([^>]*)>", re.IGNORECASE)
RECT_TAG = re.compile(r"<rect\b([^>]*)/?>", re.IGNORECASE)
GRADIENT_TAG = re.compile(r"<linearGradient\b", re.IGNORECASE)
GLYPH_TAG = re.compile(r"<(path|circle)\b([^>]*)/?>", re.IGNORECASE)


def icon_files(root: Path) -> list[Path]:
    """Every command icon in the tree: a `.svg` under a `res/icons` directory."""
    return sorted(path for path in root.glob("src/**/res/icons/*.svg") if path.is_file())


def check(path: Path) -> list[str]:
    """Findings for one command icon file (empty when it matches the palette)."""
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


def mark_files(root: Path) -> list[Path]:
    """Every application-mark tile: each product's light/dark pair and the framework's own pair."""
    files: list[Path] = []
    framework = root / "src" / "fw" / "appfw" / "res" / "marks"
    if framework.is_dir():
        files.extend(sorted(framework.glob("*.svg")))
    for res_dir in sorted(root.glob("src/apps/*/gui/res")):
        if not res_dir.is_dir():
            continue
        product_id = res_dir.parent.parent.name
        for candidate in (f"{product_id}.svg", f"{product_id}-dark.svg"):
            path = res_dir / candidate
            if path.is_file():
                files.append(path)
    return files


def check_mark(path: Path) -> list[str]:
    """Findings for one application-mark SVG (empty when it carries the tile family's construction)."""
    text = path.read_text(encoding="utf-8", errors="replace")
    match = ROOT_TAG.search(text)
    if match is None:
        return ["has no <svg> root element"]

    findings: list[str] = []
    attributes = dict(ATTRIBUTE.findall(match.group(1)))
    view_box = attributes.get("viewBox")
    if view_box != MARK_VIEW_BOX:
        findings.append(f"the <svg> root states viewBox=\"{view_box}\" (expected \"{MARK_VIEW_BOX}\")")

    rects = [dict(ATTRIBUTE.findall(rect.group(1))) for rect in RECT_TAG.finditer(text)]
    if not any(all(rect.get(key) == value for key, value in MARK_TILE.items()) for rect in rects):
        findings.append("is missing the family's rounded tile <rect x=\"10\" y=\"10\" width=\"236\" height=\"236\" rx=\"54\">")
    if not any(all(rect.get(key) == value for key, value in MARK_RIM.items()) and rect.get("stroke") for rect in rects):
        findings.append("is missing the family's inner rim <rect x=\"12.5\" y=\"12.5\" width=\"231\" height=\"231\" "
                        "rx=\"51.5\" fill=\"none\" stroke=...>")
    if GRADIENT_TAG.search(text) is None:
        findings.append("has no <linearGradient>; the tile is filled by the family's diagonal gradient")
    return findings


def glyph_geometry(text: str) -> list[str]:
    """The drawn geometry of a mark, independent of the surface it sits on: each path's `d` and each circle's
    centre and radius, in document order."""
    geometry: list[str] = []
    for match in GLYPH_TAG.finditer(text):
        attributes = dict(ATTRIBUTE.findall(match.group(2)))
        if match.group(1).lower() == "path":
            geometry.append("path " + " ".join(attributes.get("d", "").split()))
        else:
            geometry.append("circle {} {} {}".format(attributes.get("cx", ""), attributes.get("cy", ""),
                                                     attributes.get("r", "")))
    return geometry


def check_mark_pair(primary: Path, dark: Path) -> list[str]:
    """Findings for a primary mark and its dark-surface variant: both must draw the same glyph."""
    primary_geometry = glyph_geometry(primary.read_text(encoding="utf-8", errors="replace"))
    dark_geometry = glyph_geometry(dark.read_text(encoding="utf-8", errors="replace"))
    if primary_geometry != dark_geometry:
        return [f"{dark.name}: draws different glyph geometry from {primary.name}; a dark variant swaps the surface "
                f"(gradient, rim), not the drawing"]
    return []


def check_product_resources(res_dir: Path, product_id: str) -> list[str]:
    """Findings for a GUI product's mark resources: the SVG pair, the qrc aliases, app.rc and the generated `.ico`."""
    findings: list[str] = []
    primary = res_dir / f"{product_id}.svg"
    if not primary.is_file():
        return []  # a product without its own mark is not this rule's business

    dark = res_dir / f"{product_id}-dark.svg"
    if not dark.is_file():
        findings.append(f"{primary.relative_to(res_dir.parent.parent.parent.parent)}: product mark has no dark-surface "
                        f"variant beside it ({dark.name})")

    qrc = res_dir / "app.qrc"
    qrc_text = qrc.read_text(encoding="utf-8", errors="replace") if qrc.is_file() else ""
    for alias in (f"{product_id}.svg", f"{product_id}-dark.svg"):
        if not qrc.is_file() or f'alias="{alias}"' not in qrc_text:
            findings.append(f"app.qrc does not declare alias=\"{alias}\" under the /app prefix")

    rc = res_dir / "app.rc"
    if not rc.is_file() or f'"{product_id}.ico"' not in rc.read_text(encoding="utf-8", errors="replace"):
        findings.append(f"app.rc does not embed \"{product_id}.ico\" as the Windows executable icon")

    ico = res_dir / f"{product_id}.ico"
    if not ico.is_file():
        findings.append(f"missing the Windows executable icon {ico.name} (generate it with tools/vnicon from "
                        f"{primary.name})")
    else:
        findings.extend(check_ico(ico))
    return findings


def check_ico(path: Path) -> list[str]:
    """Findings for one application `.ico`: the standard size set, valid entries, PNG 256 px, 32-bit DIB below it."""
    data = path.read_bytes()
    if len(data) < 6:
        return ["is too short to be an ICO file"]
    reserved, kind, count = struct.unpack_from("<HHH", data, 0)
    if reserved != 0 or kind != 1 or count == 0:
        return ["does not start with an ICONDIR header (reserved 0, type 1, count > 0)"]

    findings: list[str] = []
    sizes: set[int] = set()
    if len(data) < 6 + 16 * count:
        return ["ICONDIRENTRY table is truncated"]
    for index in range(count):
        entry = 6 + 16 * index
        width, height, _colors, _reserved, planes, bit_count, size, offset = struct.unpack_from("<BBBBHHII", data, entry)
        edge = 256 if width == 0 else width
        sizes.add(edge)
        if (256 if height == 0 else height) != edge:
            findings.append(f"entry {index} is not square ({width}x{height})")
        if planes != 1 or bit_count != 32:
            findings.append(f"entry {index} states planes={planes} bit_count={bit_count} (expected 1 / 32)")
        if size == 0 or offset + size > len(data):
            findings.append(f"entry {index} payload is outside the file")
            continue
        payload = data[offset:offset + size]
        if edge == 256:
            if not payload.startswith(PNG_SIGNATURE):
                findings.append("the 256 px entry is not PNG-compressed")
        else:
            if len(payload) < 40:
                findings.append(f"the {edge} px entry is shorter than a BITMAPINFOHEADER")
                continue
            header, dib_width, dib_height = struct.unpack_from("<Iii", payload, 0)
            if header != 40 or dib_width != edge or dib_height != edge * 2:
                findings.append(f"the {edge} px entry is not a 32-bit DIB of {edge}x{edge} "
                                f"(header {header}, {dib_width}x{dib_height})")
    for missing in sorted(MARK_ICO_SIZES - sizes):
        findings.append(f"is missing the {missing} px image")
    for extra in sorted(sizes - MARK_ICO_SIZES):
        findings.append(f"carries an unexpected {extra} px image")
    return findings


def main() -> int:
    """Report every icon that leaves its family's rules; 0 when all of them match."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(Path(__file__).resolve().parent.parent))
    arguments = parser.parse_args()

    root = Path(arguments.root).resolve()
    files = icon_files(root)
    marks = mark_files(root)
    if not files:
        print(f"--- no icon files found under {root / 'src'}", file=sys.stderr)
        return 1
    if not marks:
        print(f"--- no application marks found under {root / 'src'}", file=sys.stderr)
        return 1

    failures = 0
    for path in files:
        for finding in check(path):
            print(f"{path.relative_to(root).as_posix()}: {finding}")
            failures += 1
    for path in marks:
        for finding in check_mark(path):
            print(f"{path.relative_to(root).as_posix()}: {finding}")
            failures += 1
    for path in marks:
        if not path.name.endswith("-dark.svg"):
            continue
        primary = path.with_name(path.name[: -len("-dark.svg")] + ".svg")
        if not primary.is_file():
            continue
        for finding in check_mark_pair(primary, path):
            print(f"{path.relative_to(root).as_posix()}: {finding}")
            failures += 1
    for res_dir in sorted(root.glob("src/apps/*/gui/res")):
        product_id = res_dir.parent.parent.name
        for finding in check_product_resources(res_dir, product_id):
            print(f"{res_dir.relative_to(root).as_posix()}: {finding}")
            failures += 1

    if failures:
        print(f"--- {failures} icon finding(s) in {len(files)} command icon(s) and {len(marks)} application mark(s)")
        return 1
    print(f"--- 0 icon finding(s) in {len(files)} command icon(s) and {len(marks)} application mark(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
