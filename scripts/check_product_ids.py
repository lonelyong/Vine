#!/usr/bin/env python3
"""check_product_ids.py — a product's id is stated by the build, and the app reads it there.

WHY THIS EXISTS. A product's id is one fact with three uses: the executable name, the product plugin root
`plugins/vine/products/<id>`, and `AppConfig::product_id`, which decides whether that root is scanned at all. The build
states it once — `vn_add_product(<target> GUI|CONSOLE ID <id>)` writes the name, the root and the `VN_PRODUCT_ID`
definition that `apps/BuildProductId.hpp` turns into `apps::kProductId`. Before this gate each main.cpp wrote the id
again (the console front end wrote it four times), so the two could disagree, and the failure was silent: the manager
scanned no product root and the product's own plugins were simply absent (appfw-app-hosts.md §2.10 / N12). A build
error cannot catch it - the C++ literal is a valid string - so it is caught here.

WHAT IT CHECKS. A product app is a `src/apps/<app>` whose CMakeLists calls `vn_add_product`; for it:

  RULE 1 - no second statement. An id the build declared must not appear as a string literal in that app's own
           sources: the app reads `apps::kProductId` instead.
  RULE 2 - the id comes from the build, always. Every `.product_id` assignment in that app's sources must name
           `apps::kProductId` on the same line. Rule 1 alone would still pass an app that declares no ID in the build
           and writes one in code - the same silent mismatch from the other side, because the build never created the
           root that runtime id names.

Both rules are about the app's own sources; `src/apps/common` is not a product and is not scanned. A directory that
does not call the helper at all keeps setting `AppConfig::product_id` in its own code, which is the documented
out-of-tree path and is out of scope here.

Usage:
    python3 scripts/check_product_ids.py

Exit status: 1 when a product app states or assigns the id itself, 0 otherwise.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APPS = ROOT / "src" / "apps"

ADD_PRODUCT_RE = re.compile(r"vn_add_product\(([^)]*)\)", re.DOTALL)
ID_RE = re.compile(r"\bID\s+([A-Za-z0-9_-]+)")
# `config.product_id = ...` / `.product_id = ...`; the right-hand side is judged by RULE 2.
ASSIGNMENT_RE = re.compile(r"\.product_id\s*=\s*([^\n]*)")
SOURCE_SUFFIXES = {".cpp", ".cc", ".cxx", ".h", ".hpp"}


def product_ids(cmakelists: Path) -> list[str]:
    """Returns the ids the caller's CMakeLists hands to vn_add_product()."""
    text = cmakelists.read_text(encoding="utf-8", errors="replace")
    ids: list[str] = []
    for call in ADD_PRODUCT_RE.finditer(text):
        match = ID_RE.search(call.group(1))
        if match is not None:
            ids.append(match.group(1))
    return ids


def is_product(cmakelists: Path) -> bool:
    """Returns whether the app declares itself a product (calls vn_add_product at all)."""
    text = cmakelists.read_text(encoding="utf-8", errors="replace")
    return ADD_PRODUCT_RE.search(text) is not None


def line_of(text: str, offset: int) -> int:
    """Returns the 1-based line a match starts on."""
    return text.count("\n", 0, offset) + 1


def main() -> int:
    findings: list[str] = []
    products = 0
    declared = 0

    for cmakelists in sorted(APPS.glob("*/CMakeLists.txt")):
        if not is_product(cmakelists):
            continue
        products += 1
        ids = product_ids(cmakelists)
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

    for finding in findings:
        print(f"  NEW  {finding}")
    print(f"--- {len(findings)} finding(s), {products} product app(s), {declared} product id(s) declared by the build")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
