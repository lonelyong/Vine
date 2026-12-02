# Bug: the 2026-12-02 comment conversion duplicated the @brief tag in 43 source files

- **Status**: Open
- **Found**: 2026-12-02
- **Module**: repository-wide (introduced by `b42e3799`)
- **Files**: every source file the conversion touched; the example in the graphics module is
  `src/viz/graphics/src/FrameResources.cpp` (the `sameTransientShape` comment)

## Symptom and impact

The comment conversion prepended `@brief` to comment blocks that already began with `@brief`, producing
`@brief @brief Creates a handle that owns nothing.` in public headers, private units and tests. The tree
carries 356 occurrences across 88 files; `git grep -c '@brief @brief' b42e3799^ -- src` finds none, so the
conversion is the single cause.

The duplicated tag is not cosmetic in the corpus this repository treats as a contract: a generated API
page renders the doubled tag, a reader sees the conversion's mistake in the first line of every second
declaration, and the "functions use `/** @brief ... */`" rule now has 356 counter-examples that a future
sweep has to distinguish from the rule itself.

## Root cause

The conversion matched `///` blocks and inserted `@brief` without checking whether the block (or its first
line) already carried one; the same pass missed the blocks whose first line was `@brief` alone. No gate
reads a doxygen comment's tag structure, so the regression landed green: `check_public_docs.py` counts
documented symbols, not duplicated tags.

## Suggested fix

One mechanical pass over the 88 files: keep the first `@brief`, delete the duplicate. Then add a check to
`check_api_style.py` (or a small dedicated check) that a single `/** */` block carries at most one
`@brief` and that `@brief` is the first tag - the same kind of rule the corpus already enforces for
chapter names and `@param` completeness. The check is the cause fix; the sweep is the repair.

## Verification plan

- The new check fails on a fixture with `@brief @brief` and passes on the corrected tree.
- `git grep -c '@brief @brief'` returns 0 (today: 88 files).
- The documentation gates stay green; a build is not needed for the comment-only sweep (the repository's
  rule for a source-comment change is the same as for docs).

## Design constraints

Touches **G6** (one spelling for one rule across the corpus) and **G12** (the comment is the interface a
reader sees).
