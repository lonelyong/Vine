#!/usr/bin/env python3
"""check_product_ids.py — a product's id is stated by the build, and the app reads it there.

WHY THIS EXISTS. A product's id is one fact with three uses: the executable name, the product plugin root
`plugins/vine/<id>`, and `AppConfig::product_id`, which decides whether that root is scanned at all. The build
states it once — `vn_add_product(<target> GUI|CONSOLE ID <id>)` writes the name, the root and the `VN_PRODUCT_ID`
definition that `apps/BuildProductId.hpp` turns into `apps::kProductId`. Before this gate each main.cpp wrote the id
again (the console front end wrote it four times), so the two could disagree, and the failure was silent: the manager
scanned no product root and the product's own plugins were simply absent (appfw-app-hosts.md §2.10 / N12). A build
error cannot catch it - the C++ literal is a valid string - so it is caught here.

WHAT IT CHECKS. A product root is a CMakeLists under `src/apps/` that calls `vn_begin_product(<id>)`; the id is
declared there and inherited by the whole subtree. A front end is any CMakeLists below that root which calls
`vn_add_product`; for it:

  RULE 1 - no second statement. An id the build declared must not appear as a string literal in that front end's own
           sources: the app reads `apps::kProductId` instead.
  RULE 2 - the id comes from the build, always. Every `.product_id` assignment in that front end's sources must name
           `apps::kProductId` on the same line. Rule 1 alone would still pass an app that declares no ID in the build
           and writes one in code - the same silent mismatch from the other side, because the build never created the
           root that runtime id names.
  RULE 3 - the ownership is the directory. A CMakeLists under `src/` must not hand `PRODUCT <id>` to `vn_add_plugin`
           for an id a product in this tree declares: that plugin belongs in `src/apps/<id>/plugins/`, where the root
           supplies the domain. `PRODUCT` stays legal for what is configured outside a product root - a test fixture,
           or a plugin built for a host that is not in this tree - so the rule is about in-tree literals only.

Rules 1 and 2 are about the front end's own sources; the product's plugin sources are not scanned, and
`src/apps/common` is not a product. A directory that does not call the helper at all keeps setting
`AppConfig::product_id` in its own code, which is the documented out-of-tree path and is out of scope here.

Usage:
    python3 scripts/check_product_ids.py

Exit status: 1 when a product app states or assigns the id itself, 0 otherwise.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
APPS = SRC / "apps"

BEGIN_PRODUCT_RE = re.compile(r"vn_begin_product\(\s*([A-Za-z0-9_-]+)\s*\)")
ADD_PRODUCT_RE = re.compile(r"vn_add_product\(([^)]*)\)", re.DOTALL)
ADD_PLUGIN_RE = re.compile(r"vn_add_plugin\(([^)]*)\)", re.DOTALL)
ID_RE = re.compile(r"\bID\s+([A-Za-z0-9_-]+)")
PRODUCT_RE = re.compile(r"\bPRODUCT\s+([A-Za-z0-9_-]+)")
# `config.product_id = ...` / `.product_id = ...`; the right-hand side is judged by RULE 2.
ASSIGNMENT_RE = re.compile(r"\.product_id\s*=\s*([^\n]*)")
COMMENT_LINE_RE = re.compile(r"(?m)^[ \t]*#.*$")
SOURCE_SUFFIXES = {".cpp", ".cc", ".cxx", ".h", ".hpp"}


def cmake_text(cmakelists: Path) -> str:
    """Returns a CMakeLists' text with whole-line comments blanked, so a commented-out call is not a call.

    The comment characters are replaced by spaces instead of being deleted: every later offset stays where it was, so
    a finding still reports the real line.
    """
    text = cmakelists.read_text(encoding="utf-8", errors="replace")
    return COMMENT_LINE_RE.sub(lambda match: " " * len(match.group(0)), text)


def product_roots() -> dict[Path, str]:
    """Returns the product roots under src/: the directory of a vn_begin_product() call, and its id."""
    roots: dict[Path, str] = {}
    for cmakelists in sorted(SRC.rglob("CMakeLists.txt")):
        for match in BEGIN_PRODUCT_RE.finditer(cmake_text(cmakelists)):
            roots[cmakelists.parent] = match.group(1)
    return roots


def inherited_id(directory: Path, roots: dict[Path, str]) -> str:
    """Returns the id of the nearest enclosing product root, or "" when the directory is outside every root."""
    for candidate in [directory, *directory.parents]:
        if candidate in roots:
            return roots[candidate]
    return ""


def product_ids(cmakelists: Path, roots: dict[Path, str]) -> list[str]:
    """Returns the ids that apply to a front end: the ones it declares, else the one its product root states."""
    text = cmake_text(cmakelists)
    ids: list[str] = []
    for call in ADD_PRODUCT_RE.finditer(text):
        match = ID_RE.search(call.group(1))
        if match is not None:
            ids.append(match.group(1))
    if not ids:
        inherited = inherited_id(cmakelists.parent, roots)
        if inherited:
            ids.append(inherited)
    return ids


def is_product(cmakelists: Path) -> bool:
    """Returns whether the directory installs a front end (calls vn_add_product at all)."""
    return ADD_PRODUCT_RE.search(cmake_text(cmakelists)) is not None


def line_of(text: str, offset: int) -> int:
    """Returns the 1-based line a match starts on."""
    return text.count("\n", 0, offset) + 1


def main() -> int:
    findings: list[str] = []
    products = 0
    declared = 0

    roots = product_roots()
    declared_ids = set(roots.values())

    for cmakelists in sorted(APPS.rglob("CMakeLists.txt")):
        if not is_product(cmakelists):
            continue
        products += 1
        ids = product_ids(cmakelists, roots)
        declared += len(ids)
        sources = sorted(p for p in cmakelists.parent.rglob("*") if p.suffix in SOURCE_SUFFIXES)

        for product_id in ids:
            literal = re.compile(r'(?:u8)?"' + re.escape(product_id) + r'"')
            for source in sources:
                text = source.read_text(encoding="utf-8", errors="replace")
                for match in literal.finditer(text):
                    findings.append(
                        f"{source.relative_to(ROOT)}:{line_of(text, match.start())}: the build's product id "
                        f'"{product_id}" is written again; read apps::kProductId (src/apps/common/vine/apps/BuildProductId.hpp)'
                    )

        for source in sources:
            text = source.read_text(encoding="utf-8", errors="replace")
            for match in ASSIGNMENT_RE.finditer(text):
                if "kProductId" in match.group(1):
                    continue
                findings.append(
                    f"{source.relative_to(ROOT)}:{line_of(text, match.start())}: AppConfig::product_id is assigned "
                    f"from '{match.group(1).strip()}'; it must come from apps::kProductId (BuildProductId.hpp), the "
                    f"one value the build declares"
                )

    # RULE 3 - a plugin inside a product's tree takes its domain from the directory. Only a plugin configured outside
    # every root states PRODUCT, and then it may name a domain this tree does not build (a fixture, a host elsewhere).
    for cmakelists in sorted(SRC.rglob("CMakeLists.txt")):
        text = cmake_text(cmakelists)
        for call in ADD_PLUGIN_RE.finditer(text):
            match = PRODUCT_RE.search(call.group(1))
            if match is None or match.group(1) not in declared_ids:
                continue
            findings.append(
                f"{cmakelists.relative_to(ROOT)}:{line_of(text, call.start())}: vn_add_plugin(... PRODUCT "
                f"{match.group(1)}) restates a product id from inside the tree; a product's own plugin belongs in "
                f"src/apps/{match.group(1)}/plugins/, where vn_begin_product supplies the domain")

    for finding in findings:
        print(f"  NEW  {finding}")
    print(f"--- {len(findings)} finding(s), {products} front end(s), {declared} product id(s), "
          f"{len(declared_ids)} product root(s) declared by the build")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
