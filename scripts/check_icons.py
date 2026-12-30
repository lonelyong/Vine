#!/usr/bin/env python3
"""Check the repository's icon rules: the one command-icon palette and the one application-mark glyph family.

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

2. APPLICATION MARKS (the identity glyphs: `src/apps/<id>/gui/res/<id>.svg` plus its optional dark-background
   colourway `<id>-dark.svg`, and the framework's own `src/fw/appfw/res/marks/app-mark.svg` + `app-mark-dark.svg`):
   * the root element is `<svg>` with `viewBox="0 0 256 256"`;
   * an application mark is a desktop glyph, not a mobile launcher tile: only the mark's own shapes (`<path>` and
     `<circle>`, optionally grouped in `<g>`) are drawn, on a transparent background. A background `<rect>`, tile or
     rim, a gradient, a filter, a mask, an image or any opacity layer is rejected - the artwork must be a silhouette
     that sits directly on whatever title bar, taskbar or window background shows it, and reads at 16 px;
   * the mark is flat: opaque solid fills/strokes only, in one product hue with at most a few tonal steps. The ink
     fills the compact canvas almost edge to edge: about 98 % of the larger dimension (roughly 250 of the 256 units),
     centred with a hairline margin, so the stock QIcon SVG engine and `tools/vnicon` render a full-size window/taskbar
     glyph and the in-app title bar can request its own slot size (the ribbon title mark uses 16 px). The gate measures
     the shape bounds (including transforms and strokes) and rejects artwork below 97 % or extending past the canvas;
   * a product's SVG mark lives in its GUI front end's `app.qrc` under the `/app` prefix (each file it ships has an
     alias) and `app.rc` embeds `<id>.ico`; the `.ico` is generated from the primary SVG with `tools/vnicon` and must
     carry the standard size set (16, 20, 24, 32, 40, 48, 64, 128, 256): the 256 px entry PNG-compressed, every
     smaller entry a 32-bit BI_RGB DIB of the matching dimensions, and every entry's ink fills the icon canvas (at
     least 97 % of its larger dimension; `vnicon` auto-fits the mark to 98 % instead of inheriting any SVG's in-app
     margins, or Explorer and the Windows taskbar show a tiny glyph);
   * the optional dark-background variant changes only `fill`/`stroke` colour values: path geometry, circle centres,
     stroke widths, structure and everything else stay identical to the primary mark, so the pair cannot drift into
     two drawings. The primary mark is the theme-neutral window/taskbar/executable icon; `-dark` only recolours the
     in-app mark for dark surfaces.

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

# The application-mark glyph family: one 256 canvas, transparent background, shapes only, flat paints.
MARK_VIEW_BOX = "0 0 256 256"
MARK_ALLOWED_TAGS = frozenset(("svg", "g", "path", "circle"))
MARK_PAINT_ATTRIBUTES = re.compile(r'\b(fill|stroke)="([^"]*)"')
MARK_OPACITY_ATTRIBUTES = re.compile(r"\b(?:fill-opacity|stroke-opacity|opacity)\s*=")
MARK_URL_PAINT = re.compile(r"\b(?:fill|stroke)\s*=\s*\"url\(#", re.IGNORECASE)

# The standard Windows icon size set a product's executable icon carries (see tools/vnicon).
MARK_ICO_SIZES = frozenset((16, 20, 24, 32, 40, 48, 64, 128, 256))
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"

MARK_CANVAS = 256.0
MARK_MIN_INK_FILL = 0.97

ATTRIBUTE = re.compile(r'([A-Za-z_:][-A-Za-z0-9_:.]*)\s*=\s*"([^"]*)"')
ROOT_TAG = re.compile(r"<svg\b([^>]*)>", re.IGNORECASE)
TAG_NAME = re.compile(r"<\s*([A-Za-z][-A-Za-z0-9_:.]*)\b")
SHAPE_TAG = re.compile(r"<(path|circle)\b", re.IGNORECASE)
MARK_TAG = re.compile(r"<(/?)(svg|g|path|circle)\b([^>]*?)(/?)>", re.IGNORECASE)
MARK_PATH_TOKEN = re.compile(r"[A-Za-z]|-?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?")
MARK_TRANSFORM_ITEM = re.compile(r"([A-Za-z]+)\(([^)]*)\)")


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
    """Every application-mark glyph: each product's SVG marks and the framework's own marks."""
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
    """Findings for one application-mark SVG (empty when it is a transparent, flat glyph on the 256 canvas)."""
    text = path.read_text(encoding="utf-8", errors="replace")
    match = ROOT_TAG.search(text)
    if match is None:
        return ["has no <svg> root element"]

    findings: list[str] = []
    attributes = dict(ATTRIBUTE.findall(match.group(1)))
    view_box = attributes.get("viewBox")
    if view_box != MARK_VIEW_BOX:
        findings.append(f"the <svg> root states viewBox=\"{view_box}\" (expected \"{MARK_VIEW_BOX}\")")

    tags = sorted({tag.lower() for tag in TAG_NAME.findall(text)})
    for tag in tags:
        if tag not in MARK_ALLOWED_TAGS:
            findings.append(f"uses <{tag}>; an application mark draws only <path>/<circle> shapes on a transparent "
                            f"background (no tile, rim, gradient, filter, mask or image)")
    if MARK_URL_PAINT.search(text):
        findings.append("paints with url(#...); an application mark uses flat opaque colours, not gradients or patterns")
    if MARK_OPACITY_ATTRIBUTES.search(text):
        findings.append("uses an opacity attribute; an application mark uses opaque flat fills/strokes")
    if SHAPE_TAG.search(text) is None:
        findings.append("draws no <path> or <circle> shape")
        return findings

    try:
        extent = mark_ink_extent(text)
    except ValueError as error:
        findings.append(f"cannot measure the mark's ink bounds: {error}")
    else:
        if extent is None:
            findings.append("draws no measurable ink")
        else:
            width, height, center_x, center_y = extent
            fill = max(width, height) / MARK_CANVAS
            if fill < MARK_MIN_INK_FILL:
                findings.append(f"ink fills only {fill:.0%} of the 256 canvas (expected about 98 %, at least 97 %); "
                                f"the window/taskbar icon renders through the stock QIcon engine and inherits the extra "
                                f"margin - scale the artwork on its canvas instead of padding it")
            elif fill > 1.0:
                findings.append(f"ink spans {fill:.0%} of the 256 canvas; the compact artwork must stay inside the canvas")
            if abs(center_x - MARK_CANVAS / 2) > 8.0 or abs(center_y - MARK_CANVAS / 2) > 8.0:
                findings.append(f"ink centre is at ({center_x:.1f}, {center_y:.1f}); centre it on the 256 canvas "
                                f"(128, 128)")
    return findings


def parse_mark_transform(value: str) -> tuple[float, float, float, float]:
    """Parses the mark's translate/scale transform list into (scale_x, scale_y, translate_x, translate_y)."""
    if not value.strip():
        return (1.0, 1.0, 0.0, 0.0)
    if re.sub(r"[A-Za-z]+\([^)]*\)", "", value).strip():
        raise ValueError(f"unsupported transform list '{value}'")
    scale_x = scale_y = 1.0
    translate_x = translate_y = 0.0
    for name, args in MARK_TRANSFORM_ITEM.findall(value):
        numbers = [float(part) for part in re.split(r"[,\s]+", args.strip()) if part]
        if name == "translate" and len(numbers) in (1, 2):
            translate_x += numbers[0]
            translate_y += numbers[1] if len(numbers) == 2 else 0.0
        elif name == "scale" and len(numbers) in (1, 2):
            scale_x *= numbers[0]
            scale_y *= numbers[1] if len(numbers) == 2 else numbers[0]
        else:
            raise ValueError(f"unsupported transform '{name}({args})' (only translate and scale are understood)")
    return (scale_x, scale_y, translate_x, translate_y)


def path_points(d: str) -> list[tuple[float, float]]:
    """Collects path points and curve control points (a conservative hull for the ink bounds) from a path `d`."""
    tokens = MARK_PATH_TOKEN.findall(d)
    index = 0
    command: str | None = None
    x = y = start_x = start_y = 0.0
    points: list[tuple[float, float]] = []

    def number() -> float:
        nonlocal index
        if index >= len(tokens) or tokens[index].isalpha():
            raise ValueError(f"path command '{command}' is missing a number")
        value = float(tokens[index])
        index += 1
        return value

    while index < len(tokens):
        token = tokens[index]
        if token.isalpha():
            command = token
            index += 1
            if command in "Zz":
                x, y = start_x, start_y
                continue
        if command is None:
            raise ValueError("path does not start with a command")
        if command in "Mm":
            nx, ny = number(), number()
            if command == "m":
                nx, ny = nx + x, ny + y
            x, y = nx, ny
            start_x, start_y = x, y
            points.append((x, y))
            command = "l" if command == "m" else "L"
        elif command in "Ll":
            nx, ny = number(), number()
            if command == "l":
                nx, ny = nx + x, ny + y
            x, y = nx, ny
            points.append((x, y))
        elif command in "Hh":
            nx = number()
            x = nx + x if command == "h" else nx
            points.append((x, y))
        elif command in "Vv":
            ny = number()
            y = ny + y if command == "v" else ny
            points.append((x, y))
        elif command in "Qq":
            cx, cy, nx, ny = number(), number(), number(), number()
            if command == "q":
                cx, cy, nx, ny = cx + x, cy + y, nx + x, ny + y
            points.extend([(cx, cy), (nx, ny)])
            x, y = nx, ny
        elif command in "Cc":
            c1x, c1y, c2x, c2y, nx, ny = (number() for _ in range(6))
            if command == "c":
                c1x, c1y, c2x, c2y, nx, ny = (c1x + x, c1y + y, c2x + x, c2y + y, nx + x, ny + y)
            points.extend([(c1x, c1y), (c2x, c2y), (nx, ny)])
            x, y = nx, ny
        else:
            raise ValueError(f"unsupported path command '{command}' (only M/L/H/V/Q/C/Z are understood)")
    return points


def mark_ink_extent(text: str) -> tuple[float, float, float, float] | None:
    """Returns (width, height, centre_x, centre_y) of the mark's geometry in 256-canvas coordinates, expanding stroked
    paths by half their stroke width and including curve control points (a conservative hull)."""
    stack: list[dict[str, object]] = [{"stroke": "none", "stroke-width": "0", "transform": (1.0, 1.0, 0.0, 0.0)}]
    min_x = min_y = float("inf")
    max_x = max_y = float("-inf")

    def union(left: float, top: float, right: float, bottom: float) -> None:
        nonlocal min_x, min_y, max_x, max_y
        min_x = min(min_x, left)
        min_y = min(min_y, top)
        max_x = max(max_x, right)
        max_y = max(max_y, bottom)

    for match in MARK_TAG.finditer(text):
        closing, name, attributes, self_closing = match.group(1), match.group(2).lower(), match.group(3), match.group(4)
        if closing:
            if name == "g" and len(stack) > 1:
                stack.pop()
            continue
        attributes = dict(ATTRIBUTE.findall(attributes))
        context = dict(stack[-1])
        for key in ("stroke", "stroke-width"):
            if key in attributes:
                context[key] = attributes[key]
        parent_scale_x, parent_scale_y, parent_tx, parent_ty = context["transform"]
        if "transform" in attributes:
            local_scale_x, local_scale_y, local_tx, local_ty = parse_mark_transform(attributes["transform"])
            scale_x = parent_scale_x * local_scale_x
            scale_y = parent_scale_y * local_scale_y
            translate_x = parent_scale_x * local_tx + parent_tx
            translate_y = parent_scale_y * local_ty + parent_ty
        else:
            scale_x, scale_y, translate_x, translate_y = parent_scale_x, parent_scale_y, parent_tx, parent_ty
        context["transform"] = (scale_x, scale_y, translate_x, translate_y)
        if name == "g":
            if not self_closing:
                stack.append(context)
            continue

        current_scale = max(abs(scale_x), abs(scale_y))
        stroke = context.get("stroke", "none")
        try:
            stroke_width = float(context.get("stroke-width", "0"))
        except (TypeError, ValueError) as error:
            raise ValueError(f"invalid stroke-width '{context.get('stroke-width')}'") from error
        half_stroke = stroke_width * current_scale / 2 if stroke not in (None, "none") else 0.0

        def to_canvas(point_x: float, point_y: float) -> tuple[float, float]:
            return (point_x * scale_x + translate_x, point_y * scale_y + translate_y)

        if name == "path":
            points = path_points(attributes.get("d", ""))
            if not points:
                continue
            mapped = [to_canvas(px, py) for px, py in points]
            union(min(px for px, _ in mapped) - half_stroke, min(py for _, py in mapped) - half_stroke,
                  max(px for px, _ in mapped) + half_stroke, max(py for _, py in mapped) + half_stroke)
        elif name == "circle":
            cx = float(attributes.get("cx", "0"))
            cy = float(attributes.get("cy", "0"))
            radius = float(attributes.get("r", "0")) * current_scale + half_stroke
            px, py = to_canvas(cx, cy)
            union(px - radius, py - radius, px + radius, py + radius)

    if max_x < min_x or max_y < min_y:
        return None
    return (max_x - min_x, max_y - min_y, (min_x + max_x) / 2, (min_y + max_y) / 2)


def paint_neutral(text: str) -> str:
    """The mark's markup with paint colour values replaced by a placeholder, so two files can be compared for one
    drawing independent of their palette."""
    def replace(match: re.Match[str]) -> str:
        name, value = match.group(1), match.group(2)
        return f'{name}="{value if value in ("none", "currentColor") else "*"}"'

    return " ".join(MARK_PAINT_ATTRIBUTES.sub(replace, text).split())


def check_mark_pair(primary: Path, dark: Path) -> list[str]:
    """Findings for a primary mark and its dark-background colourway: both must draw the same glyph."""
    if not primary.is_file():
        return [f"{dark.name}: has no primary mark {primary.name} beside it"]
    primary_drawing = paint_neutral(primary.read_text(encoding="utf-8", errors="replace"))
    dark_drawing = paint_neutral(dark.read_text(encoding="utf-8", errors="replace"))
    if primary_drawing != dark_drawing:
        return [f"{dark.name}: draws a different glyph from {primary.name}; a dark-surface variant may change only "
                f"fill/stroke colours"]
    return []


def check_product_resources(res_dir: Path, product_id: str) -> list[str]:
    """Findings for a GUI product's mark resources: the SVG marks, qrc aliases, app.rc and the generated `.ico`."""
    findings: list[str] = []
    primary = res_dir / f"{product_id}.svg"
    if not primary.is_file():
        return []  # a product without its own mark is not this rule's business

    dark = res_dir / f"{product_id}-dark.svg"
    shipped_marks = [primary] + ([dark] if dark.is_file() else [])

    qrc = res_dir / "app.qrc"
    qrc_text = qrc.read_text(encoding="utf-8", errors="replace") if qrc.is_file() else ""
    for mark in shipped_marks:
        alias = mark.name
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


def dib_ink_fill(payload: bytes, edge: int) -> tuple[int, int] | None:
    """Largest ink extent (width, height) in pixels of one 32-bit BI_RGB DIB entry, from pixels whose alpha is non-zero."""
    pixels_base = 40
    if len(payload) < pixels_base + edge * edge * 4:
        return None
    min_x = edge
    min_y = edge
    max_x = -1
    max_y = -1
    for y in range(edge):
        row = pixels_base + y * edge * 4
        for x in range(edge):
            if payload[row + x * 4 + 3] != 0:
                min_x = min(min_x, x)
                min_y = min(min_y, y)
                max_x = max(max_x, x)
                max_y = max(max_y, y)
    if max_x < min_x or max_y < min_y:
        return (0, 0)
    return (max_x - min_x + 1, max_y - min_y + 1)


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
                continue
            extent = dib_ink_fill(payload, edge)
            if extent is None or max(extent) < edge * 0.97:
                covered = 0 if extent is None else max(extent)
                findings.append(f"the {edge} px entry's ink fills only {covered}/{edge} px of its canvas; "
                                f"the icon must be auto-fitted by tools/vnicon (>= 97 % of the larger dimension)")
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
