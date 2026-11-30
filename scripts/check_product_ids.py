#!/usr/bin/env python3
"""check_product_ids.py — a product's id is stated by the build, never again by the app.

WHY THIS EXISTS. A product's id is one fact with three uses: the executable name, the product plugin root
`plugins/vine/apps/<id>`, and `AppConfig::product_id`, which decides whether that root is scanned at all. The build
states it once — `vn_add_product(<target> GUI|CONSOLE ID <id>)` writes the name, the root and the `VN_PRODUCT_ID`
definition that `apps/BuildProductId.hpp` turns into `apps::kProductId`. Before this gate each main.cpp wrote the id
again (the console front end wrote it four times), so the two could disagree, and the failure was silent: the manager
scanned no product root and the product's own plugins were simply absent (appfw-app-hosts.md 2.15 / N12). A build
error cannot catch it - the C++ literal is a valid string - so it is caught here.

WHAT IT CHECKS. For every `vn_add_product(... ID <id>)` under `src/apps`, `<id>` must not appear as a string literal
in that app's own sources: the app reads `apps::kProductId` instead. A product that declares no id has nothing to
duplicate and is not checked; a product that does not call the helper at all keeps setting `AppConfig::product_id` in
its own code, which is the documented out-of-tree path and is out of scope here.

Usage:
    python3 scripts/check_product_ids.py

Exit status: 1 when an app still spells the id the build already declared, 0 otherwise.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APPS = ROOT / "src" / "apps"

ADD_PRODUCT_RE = re.compile(r"vn_add_product\(([^)]*)\)", re.DOTALL)
ID_RE = re.compile(r"\bID\s+([A-Za-z0-9_-]+)")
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


def main() -> int:
    findings: list[str] = []
    declared = 0

    for cmakelists in sorted(APPS.glob("*/CMakeLists.txt")):
        for product_id in product_ids(cmakelists):
            declared += 1
            literal = re.compile(r'(?:u8)?"' + re.escape(product_id) + r'"')
            sources = sorted(p for p in cmakelists.parent.rglob("*") if p.suffix in SOURCE_SUFFIXES)
            for source in sources:
                text = source.read_text(encoding="utf-8", errors="replace")
                for match in literal.finditer(text):
                    line = text.count("\n", 0, match.start()) + 1
                    findings.append(
                        f"{source.relative_to(ROOT)}:{line}: the build's product id \"{product_id}\" is written again; "
                        f"read apps::kProductId (src/apps/common/vine/apps/BuildProductId.hpp)"
                    )

    for finding in findings:
        print(f"  NEW  {finding}")
    print(f"--- {len(findings)} finding(s), {declared} product id(s) declared by the build")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
