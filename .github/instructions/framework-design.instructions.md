---
name: Framework Design Constraints
description: 'Use when designing or reviewing a framework, module boundary, layering, public API, class responsibility, extension point, or writing a design doc / ADR / refactor plan: how to cite the G1-G14 constraints, what a design point must state, and when a violation is acceptable.'
applyTo:
  - '.ai/design/**'
  - '.ai/decisions/**'
  - 'src/**/sdk/**'
  - 'docs/guides/**'
---

# Framework Design Constraints — How to Apply

The fourteen principles `G1`–`G14` and the question each one turns into live in
`.github/copilot-instructions.md` (`## Framework Design Constraints`). Read them there; this
file does not repeat the table.

## Rules

- **Name the principle, not the taste.** In a review or a design discussion write "this is
  `G7`: the complexity moved into a callback the caller must now learn", not "this is ugly".
  Check correctness first, then `G1`–`G14`, then style.
- **A boundary is drawn by subject and lifetime (`G14`), not by cost.** When a design splits a
  type or a parameter "so the cheap case stays cheap", ask what each half OWNS: if the answer is
  the same thing, the split is by cost and it will drift the moment the implementation changes. A
  cost that is not paid every frame is measured once, recorded where the code or the ADR lives,
  and then left alone — it does not get to reshape a public type. Only a per-frame cost may, and
  it is measured, not asserted (`G10`).
- **Design points state the trade-off.** A design point in `.ai/design/` says which `G#` it
  serves and which one it pays for. A point that trades away a principle names the principle.
- **Rejected options name their `G#`.** A `D#` row says which principle the option would have
  violated, or which one it was trying to protect — that is why it lost.
- **Non-goals and known gaps are `G8` evidence.** An extension point without a consumer today
  belongs in `.ai/backlog/`, not in the code.
- **`G13` decides placement, `G8` decides existence.** When a modeling type starts holding an
  algorithm, or a geometry type starts holding identity, cite `G13` and move the fact to the side
  that owns it — that move is not gated on a new consumer appearing.
- **Violations are allowed, unstated ones are not.** If a deadline, an ABI constraint or a
  measured cost wins over a principle, write the number and the reason where the code lives
  or in the ADR.
- **Fix the cause, not the symptom.** A finding whose cause is a rule the framework owns (a build
  helper, an export boundary, a gate, a lifetime protocol) is closed by redesigning that rule ONCE
  and deleting the workaround; a platform guard that leaves the same defect on the other platform is
  a patch, and a redesign names its rejected alternatives (`G1` / `G10`). See "Fixing a Finding" in
  `.github/copilot-instructions.md`.
- **An unused public API is not a finding by itself.** `G8` rejects a capability built for an
  imagined consumer; it does not authorize deleting vocabulary that names a fact of its own type
  (a stage's `name()` and geometry, a borrowed identity view). Correct the wrong answer, the wrong
  name or the wrong doc, and treat removal as a public-API change that needs an explicit go (see
  "A Finding About a Public Surface" in `.github/copilot-instructions.md`).
- **One fact one home.** Do not restate a header contract, a test or a principle body in a
  design doc; cite the `G#`, the header or the test name.
- **Name the remedy, not only the symptom.** A review finding or design objection proposes the
  named restructuring and the `G#` it serves; a refactor must reduce the number of concepts a
  reader holds (`G7`), not relocate the same complexity.
- **Doubt non-trivial decisions before they stand.** For changes that cross a boundary, alter a
  public/ABI surface or assert a property the compiler cannot check (lifetime, threading,
  ownership), run `.github/skills/doubt-driven-review/SKILL.md`: the reviewer receives the artifact
  and its contract, never the author's conclusion.

## Scope

These rules apply to design docs, ADRs, public SDK headers and user guides. They do not
require a design doc for internal refactors that change no boundary — `G8` applies there too.
