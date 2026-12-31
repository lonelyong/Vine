---
name: doubt-driven-review
description: |
  **ADVERSARIAL FRESH-CONTEXT REVIEW** — Cross-examine a non-trivial design decision, interface
  change, lifetime/threading claim or boundary change before it stands. Use when a change crosses a
  module boundary, alters a public/ABI surface, asserts a property the compiler cannot check, or
  touches concurrency, ownership or lifetime. Not for mechanical edits, formatting, file moves or
  documentation-only changes.
---

# Doubt-Driven Review

A confident answer is not a correct one, and a long session turns assumptions into "facts" without
anyone noticing. This workflow materializes a fresh-context reviewer biased to **disprove** a
non-trivial decision while correcting it is still cheap. It is an in-flight check, not a substitute
for `.github/copilot-instructions.md` → Review Rules, the `G1`–`G14` constraints, the design-doc
workflow (`.github/skills/design-docs/SKILL.md`) or the repository's gates.

Adapted from `addyosmani/agent-skills` (`skills/doubt-driven-development`, MIT) for this
repository's contract-first workflow.

## When It Applies

Apply it when the decision is non-trivial — at least one is true:

- it introduces or changes branching logic in a shared path;
- it crosses a module or plugin boundary, or changes a public/ABI surface;
- it asserts something the compiler cannot verify: thread safety, ordering, lifetime, ownership,
  idempotence, an invariant;
- its correctness depends on context a future reader cannot see (a device quirk, a race, a build
  rule, a format constraint);
- its blast radius is hard to reverse (ABI, persisted format, public API).

Do **not** run it for mechanical edits (renames, formatting, file moves), following a clear
instruction, reading or summarizing code, or a one-line change with obvious correctness. If every
click were doubted, nothing would ship.

## The Cycle

```
Doubt cycle:
- [ ] Step 1: CLAIM      — wrote the decision, why it matters and the contract it must satisfy
- [ ] Step 2: EXTRACT    — isolated the smallest artifact + contract, without reasoning or verdict
- [ ] Step 3: DOUBT      — sent it to a fresh-context reviewer with an adversarial prompt
- [ ] Step 4: RECONCILE  — classified every finding against the artifact and contract
- [ ] Step 5: STOP       — met a stop condition (no actionable findings, 3 cycles, or user override)
```

### Step 1: CLAIM — surface what stands

Write two or three lines: the decision, why it matters, and the contract it must satisfy (`G#`,
header contract, design point `§N.M`, acceptance test, or spec). If you cannot state it that
compactly, you have a hunch rather than a decision; make it explicit before scrutinizing it.

### Step 2: EXTRACT — the smallest reviewable unit

The reviewer needs the **artifact** and the **contract**, not the journey:

- Code: the diff or the function, not the whole file; decompose a large change first.
- Design decision: the proposal in 3–5 sentences plus the constraints it must satisfy.
- Contract: the header `@brief` / `@param` / `@return`, the relevant `G#` and `.ai/design/` point,
  the thread-contract label or the acceptance test.

Strip your reasoning and your conclusion. Include evidence that could contradict the claim (a
caller, a guard, a failing test, a memory trap).

### Step 3: DOUBT — fresh context, adversarial framing

Use a fresh-context reviewer (for example a subagent started with only the artifact and contract).
If no fresh context is available, do a self-review with a hard separator and label the result
**degraded** in the output; do not present it as fresh-context review. Only invoke an external tool
or CLI when the user has explicitly authorized that exact command.

Pass **ARTIFACT + CONTRACT only — never the CLAIM**. The prompt must ask the reviewer to find
problems, not to approve:

```
Adversarial review. Find what is wrong with this artifact.
Assume the author is overconfident. Look for:
- unstated assumptions;
- edge cases and failure paths not handled;
- hidden coupling, shared state or lifetime mistakes;
- ways the contract could be violated or silently weakened;
- thread-safety, ownership or ABI claims the evidence does not support;
- existing conventions, G1-G14 constraints or design points this would break.

Do NOT validate or summarize. Find issues, or state explicitly that you cannot find any after
thorough examination.

ARTIFACT: <...>
CONTRACT: <...>
```

### Step 4: RECONCILE — fold findings back against the text

Classify every finding against the artifact and contract:

- **Contract misread** — the reviewer lacked context; record why, no change.
- **Actionable** — a real defect, missing test, unstated assumption or violated rule; fix it now or
  record it as a tracked backlog item with its trigger.
- **Trade-off** — a real cost the design accepts; state it where the decision lives (design point,
  ADR or header `@note`) with the `G#` it pays.
- **Noise** — out of scope or factually wrong; dismiss with the reason.

Do not defer to the reviewer automatically, and do not rubber-stamp it either. Every actionable
finding either changes the artifact or gets an explicit reason.

### Step 5: STOP — bounded loop

Stop when the reviewer finds no actionable issue, when three cycles have run, or when the user
overrides. Do not re-run on an unchanged artifact. If two or more cycles produced substantive
findings but zero were classified actionable, that is **doubt theater** — stop and escalate to the
user instead of looping.

## Interaction With Existing Rules

- A failing test written first is a concrete disproof for behavioural claims: write it before the
  fix, then run this cycle for the design around it.
- External API facts follow `External API References` in `.github/copilot-instructions.md`; this
  cycle checks whether the artifact satisfies its contract, not whether the API exists.
- Review Rules run as the post-hoc gate on the finished change; this runs while the decision is
  still cheap to change.
- The result of a durable decision belongs in `.ai/` per `design-docs`; do not leave the argument
  only in chat.

## Verification

- [ ] The decision was non-trivial by the criteria above, or the skill was skipped with a reason.
- [ ] The reviewer received ARTIFACT + CONTRACT, not the CLAIM or the author's reasoning.
- [ ] The prompt asked for issues, not validation.
- [ ] Every finding was classified with a reason; actionable ones were fixed or tracked.
- [ ] A stop condition was met; no rerun on an unchanged artifact.
- [ ] Any degraded self-review or skipped step was stated in the output.
