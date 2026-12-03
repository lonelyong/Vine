#!/usr/bin/env python3
"""check_header_symbols.py — a public header may only name members that exist.

WHY THIS EXISTS. A header's comments are where the public contract is read, and the SDK's own
spelling of a value is the one a host can call. When a fluent property spelling replaces a
`setX` setter, the sentence that named the setter survives (`RenderPass::setDepthView` outlived
the method it named), and nothing compiled it, so a reader follows a pointer to a member that
does not exist. `check_cross_refs.py` catches the same drift for `name.md §N.M`; this is the
header half of that rule (review 41 V9, `.ai/bugs/graphics-sdk-comments-name-removed-setters.md`).

THE RULE, exactly — the decidable half the record asks for:

  * every `Class::member` a comment spells in a public SDK header (`src/**/sdk/**/*.hpp`) must
    name a member the SDK declares: a field, a method, a nested type or an enumerator of `Class`
    itself, or one it inherits from a base the SDK also declares;
  * a reference whose class the SDK does not declare is SKIPPED — `std::vector`, `vn::math`,
    `imaging::Image`, a third-party type: the gate judges the SDK's own vocabulary, and a
    namespace or a foreign type has no declaration here to resolve against;
  * a class with at least one base the SDK does not declare makes its missing members
    UNDECIDABLE (that base could declare them), so those references are skipped, not guessed.

WHAT IS DELIBERATELY NOT CHECKED, so the green means what it says:

  * a bare member name without its class (`setDepthView` in running prose) has no owner to
    resolve against and stays the reviewer's half; every such sentence in the corpus was
    corrected by the same batch that added this gate;
  * a stale CLASS name (`RenderPss::frame`) reads exactly like a foreign type, so it is
    skipped; the rule is member resolution, which is where the recorded drift was.

THE ESCAPE HATCH: a line carrying `drift-ok` is skipped — for a sentence that must name
something absent (a removed member the comment is about), the same hatch the other gates use.

SELF-TEST: `--self-test` runs both directions on a synthetic corpus — an inherited member and a
declared one pass, a missing member fails, and a foreign class is skipped.

Usage:
    python3 scripts/check_header_symbols.py
    python3 scripts/check_header_symbols.py --self-test
"""

from __future__ import annotations

import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SDK_GLOB = "src/**/sdk/**/*.hpp"
ESCAPE_MARKER = "drift-ok"

REFERENCE_RE = re.compile(r"(?<![\w:])([A-Za-z_]\w*)::([A-Za-z_]\w*)")
# `class` / `struct` / `union` / `enum` followed by an optional export macro and the type's name.
# `enum class Kind` is ONE head: the optional `class|struct` after `enum` is consumed here.
HEAD_RE = re.compile(
    r"\b(class|struct|union|enum)\s+(?:(?:class|struct)\s+)?(?:VN_[A-Z0-9_]+_API\s+)?([A-Za-z_]\w*)"
)
API_MACRO_RE = re.compile(r"VN_[A-Z0-9_]+_API")
BASE_NOISE = {"public", "protected", "private", "virtual"}

# Words that are never a declared member name. Built-in type names (and `std`, which only ever
# appears before `::`) are included so an over-inclusive scan cannot turn a type spelling into a
# member; `operator` covers `operator==` and friends.
KEYWORDS = set(
    """
    alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t char32_t
    class compl concept const consteval constexpr constinit const_cast continue co_await co_return co_yield
    decltype default delete do double dynamic_cast else enum explicit export extern false float for friend
    goto if inline int long mutable namespace new noexcept not not_eq nullptr operator or or_eq private
    protected public register reinterpret_cast requires return short signed sizeof static static_assert
    static_cast struct switch template this thread_local throw true try typedef typeid typename union
    unsigned using virtual void volatile wchar_t while xor xor_eq
    final override
    int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t size_t ptrdiff_t intptr_t uintptr_t
    std
    """.split()
)


@dataclass
class TypeFacts:
    """What one declaration states about one type name (the union of every declaration of it)."""

    members: set[str] = field(default_factory=set)
    bases: list[str] = field(default_factory=list)


def blank_comments(text: str) -> str:
    """Comments and string literals replaced by spaces, newlines kept, so offsets stay usable.

    The symbol table must not read prose: `as setDepthView, or ...` inside a doc block would
    otherwise declare a "member" named `setDepthView` and the gate would bless the very drift
    it exists to catch.
    """
    out: list[str] = []
    index = 0
    length = len(text)
    while index < length:
        char = text[index]
        if char in "\"'":
            quote = char
            out.append(" ")
            index += 1
            while index < length and text[index] != quote:
                if text[index] == "\\" and index + 1 < length:
                    out.append(" " if text[index] != "\n" else "\n")
                    index += 1
                out.append("\n" if text[index] == "\n" else " ")
                index += 1
            if index < length:
                out.append(" ")
                index += 1
        elif text.startswith("//", index):
            end = text.find("\n", index)
            end = length if end < 0 else end
            out.append(" " * (end - index))
            index = end
        elif text.startswith("/*", index):
            end = text.find("*/", index + 2)
            end = length if end < 0 else end + 2
            out.append("".join("\n" if c == "\n" else " " for c in text[index:end]))
            index = end
        else:
            out.append(char)
            index += 1
    return "".join(out)


def comments_of(text: str) -> list[tuple[int, str]]:
    """(line, text) for every comment, one entry per comment LINE so `drift-ok` stays per line."""
    found: list[tuple[int, str]] = []
    index = 0
    length = len(text)
    line = 1
    while index < length:
        char = text[index]
        if char in "\"'":
            quote = char
            index += 1
            while index < length and text[index] != quote:
                if text[index] == "\\":
                    index += 1
                if index < length and text[index] == "\n":
                    line += 1
                index += 1
            index += 1
        elif text.startswith("//", index):
            end = text.find("\n", index)
            end = length if end < 0 else end
            found.append((line, text[index:end]))
            index = end
        elif text.startswith("/*", index):
            end = text.find("*/", index + 2)
            end = length if end < 0 else end + 2
            for offset, content in enumerate(text[index:end].split("\n")):
                found.append((line + offset, content))
            line += text[index:end].count("\n")
            index = end
        else:
            if char == "\n":
                line += 1
            index += 1
    return found


def skip_group(text: str, start: int, opener: str, closer: str) -> int:
    """Index just past the group opened at @p start (nesting counted); @p start when unbalanced."""
    depth = 0
    for index in range(start, len(text)):
        if text[index] == opener:
            depth += 1
        elif text[index] == closer:
            depth -= 1
            if depth == 0:
                return index + 1
    return len(text)


def split_top_level(text: str, separator: str = ",", angles: bool = True) -> list[str]:
    """Splits on @p separator outside (), [], {} (and <> when @p angles) — base and enumerator lists.

    An enum body must NOT count angles: `LongRunning = 1u << 1` is a shift, and counting its `<`
    as a template bracket would swallow every later enumerator (which is exactly how the first
    run of this gate blessed a nonexistent flag).
    """
    parts: list[str] = []
    depth = 0
    current = ""
    for char in text:
        if char in "([{" or (angles and char == "<"):
            depth += 1
        elif char in ")]}" or (angles and char == ">"):
            depth -= 1
        if char == separator and depth == 0:
            parts.append(current)
            current = ""
        else:
            current += char
    parts.append(current)
    return parts


def declared_names(body: str) -> set[str]:
    """Member names declared at @p body's own scope (nested bodies skipped, parameters skipped).

    A name counts when it is followed by one of `( ; = { [ : )` — the shapes a declarator has.
    That is deliberately over-inclusive (a local in an initializer would count); the direction
    that matters is the opposite one: a member that does NOT appear can never resolve.
    """
    names: set[str] = set()
    index = 0
    length = len(body)
    while index < length:
        char = body[index]
        if char == "(":
            # `void (*callback)(...)`: the declarator name lives INSIDE the first group.
            pointer = re.match(r"\(\s*[*&]+\s*([A-Za-z_]\w*)\s*[*&]*\s*\)", body[index:])
            if pointer is not None:
                names.add(pointer.group(1))
            index = skip_group(body, index, "(", ")")
        elif char == "{":
            index = skip_group(body, index, "{", "}")
        elif char == "[":
            index = skip_group(body, index, "[", "]")
        elif char.isalpha() or char == "_":
            end = index
            while end < length and (body[end].isalnum() or body[end] == "_"):
                end += 1
            word = body[index:end]
            after = end
            while after < length and body[after] in " \t\r\n":
                after += 1
            if word not in KEYWORDS and after < length and body[after] in ";={[:,()":
                names.add(word)
            index = end
        else:
            index += 1
    return names


def parse_bases(segment: str) -> list[str]:
    """Base type names of a class head's `: ...` segment (access, `virtual` and API macros dropped)."""
    bases: list[str] = []
    for part in split_top_level(segment):
        tokens = [
            token
            for token in re.findall(r"[A-Za-z_]\w*", part)
            if token not in BASE_NOISE and API_MACRO_RE.fullmatch(token) is None
        ]
        if tokens:
            bases.append(tokens[0])
    return bases


def enumerators_of(body: str) -> set[str]:
    """Enumerator names of an enum body."""
    names: set[str] = set()
    for part in split_top_level(body, angles=False):
        match = re.match(r"\s*([A-Za-z_]\w*)", part)
        if match is not None:
            names.add(match.group(1))
    return names


def parse_type_facts(text: str) -> list[tuple[str, TypeFacts]]:
    """Every type (class / struct / union / enum) @p text declares, with its members and bases."""
    blanked = blank_comments(text)
    facts: list[tuple[str, TypeFacts]] = []
    for head in HEAD_RE.finditer(blanked):
        kind = head.group(1)
        name = head.group(2)
        # A template parameter (`template <class T>`) is not a type declaration, and a qualified
        # name (`friend class vn::async::Timer;`) names a type this file does not declare.
        after_name = head.end()
        while after_name < len(blanked) and blanked[after_name] in " \t":
            after_name += 1
        if blanked.startswith("::", after_name):
            continue
        if after_name < len(blanked) and blanked[after_name] in ">,":
            continue
        # Find the head's terminator: `{` opens the body, `:` starts a base list, `;` is a
        # forward declaration - and a forward declaration states nothing about members, so a
        # type known only by one (Qt's `QObject`, a PImpl block declared in the implementation)
        # stays FOREIGN: resolving against it would invent findings for members another module owns.
        scan = head.end()
        brace = blanked.find("{", scan)
        semicolon = blanked.find(";", scan)
        if brace < 0:
            continue
        if 0 <= semicolon < brace:
            continue
        depth = skip_group(blanked, brace, "{", "}")
        body = blanked[brace + 1 : depth - 1]
        if kind == "enum":
            # An enum's `: std::uint8_t` is its underlying type, not a base list.
            facts.append((name, TypeFacts(enumerators_of(body))))
            continue
        colon = blanked.find(":", scan)
        bases = parse_bases(blanked[colon + 1 : brace]) if 0 <= colon < brace else []
        facts.append((name, TypeFacts(declared_names(body), bases)))
    return facts


def resolve(types: dict[str, TypeFacts], class_name: str, member: str, seen: set[str]) -> bool | None:
    """True / False when decidable; None when a base the SDK does not declare could hold @p member."""
    if class_name not in types:
        return None
    if member in types[class_name].members:
        return True
    if class_name in seen:
        return None
    seen.add(class_name)
    undecided = False
    for base in types[class_name].bases:
        verdict = resolve(types, base, member, seen)
        if verdict is True:
            return True
        if verdict is None:
            undecided = True
    return None if undecided else False


def symbol_table(sources: dict[str, str]) -> dict[str, TypeFacts]:
    """The union of every type declaration the corpus carries, by name.

    Declarations of one name merge (a nested enum `Kind` in two classes is one entry here), which
    over-approximates resolution: a member of ANY declaration by that name resolves. The direction is
    deliberate - the gate must never redden on a member that exists somewhere by that spelling.
    """
    types: dict[str, TypeFacts] = {}
    for text in sources.values():
        for name, facts in parse_type_facts(text):
            known = types.setdefault(name, TypeFacts())
            known.members |= facts.members
            for base in facts.bases:
                if base not in known.bases:
                    known.bases.append(base)
    return types


def check_references(sources: dict[str, str], types: dict[str, TypeFacts]) -> list[str]:
    """One finding per `Class::member` a comment of @p sources names that @p types does not declare."""
    findings: list[str] = []
    for source_name in sorted(sources):
        for line, comment in comments_of(sources[source_name]):
            if ESCAPE_MARKER in comment:
                continue
            for class_name, member in REFERENCE_RE.findall(comment):
                if member == "operator":
                    continue  # `Key::operator<` spells an operator; its name is not an identifier
                if resolve(types, class_name, member, set()) is False:
                    findings.append(
                        f"{source_name}:{line}: `{class_name}::{member}` names no member the SDK declares"
                    )
    return findings


def check_corpus(sources: dict[str, str]) -> list[str]:
    """One finding per `Class::member` a comment names that the corpus does not declare."""
    return check_references(sources, symbol_table(sources))


SELF_TEST_SOURCES = {
    "SelfBase.hpp": """
class VN_TEST_API Base
{
  public:
    void inherited();
};
""",
    "SelfWidget.hpp": """
class VN_TEST_API Widget : public Base
{
  public:
    /// Draws it (see Base::inherited and Widget::draw).
    void draw();
    /// The width (see Widget::setWidth - this name must fail).
    int width{ 1 };
  private:
    struct Impl;
    Impl* impl{ nullptr };
};

/// `std::uint8_t` is foreign, and `Missing::x` cannot be judged: both are skipped.
enum class Kind : std::uint8_t { A, B };
""",
}


def self_test() -> int:
    findings = check_corpus(SELF_TEST_SOURCES)
    problems: list[str] = []
    if not any("Widget::setWidth" in finding for finding in findings):
        problems.append("a missing member was not reported")
    for accepted in ("Base::inherited", "Widget::draw", "Widget::width", "Widget::Impl", "Widget::impl"):
        if any(accepted in finding for finding in findings):
            problems.append(f"a resolvable member was reported: {accepted}")
    if any("std::uint8_t" in finding or "Missing::x" in finding for finding in findings):
        problems.append("a foreign class was judged")
    if len(findings) != 1:
        problems.append(f"expected exactly one finding, got {len(findings)}: {findings}")
    for problem in problems:
        print(f"self-test: {problem}")
    if problems:
        return 1
    print("self-test: OK (one missing member reported, declared/inherited/enumerator/foreign all handled).")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return self_test()
    headers = sorted(ROOT.glob(SDK_GLOB))
    if not headers:
        print(f"check_header_symbols: `{SDK_GLOB}` matched no file - the gate would silently cover nothing")
        return 1
    sources = {str(path.relative_to(ROOT)): path.read_text(encoding="utf-8", errors="replace") for path in headers}
    findings = check_corpus(sources)
    for finding in findings:
        print(f"  {finding}")
    print(f"--- {len(findings)} finding(s) in {len(headers)} public SDK header(s)")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
