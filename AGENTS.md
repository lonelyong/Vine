# Project guidance for coding agents

This is the shared entry point for coding agents that read `AGENTS.md` (including OpenAI Codex and OpenCode).
Copilot-specific instructions stay under `.github/`.

## Read first

- `.ai/README.md` — the machine-checked index of repository-versioned AI knowledge: current design, decisions,
  open backlog, memory notes and bug postmortems.
- Before changing a module, read its design page under `.ai/design/`, its open backlog under `.ai/backlog/`, and its
  live facts and traps under `.ai/memory/`.
- `.github/copilot-instructions.md` — project coding guidelines, documentation language rules, naming, ownership
  vocabulary and framework design constraints `G1`–`G14`.
- `.github/instructions/framework-design.instructions.md` — how to apply and cite `G1`–`G14` in design docs, ADRs and
  reviews.
- `.github/skills/design-docs/SKILL.md` — documentation workflow and templates for `.ai/design`, `.ai/decisions`,
  `.ai/backlog`, `.ai/memory` and `.ai/bugs`.
- `.github/skills/doubt-driven-review/SKILL.md` — adversarial fresh-context review for non-trivial design,
  boundary, lifetime and threading decisions.

## Working rules

- Follow `G1`–`G14`; state any trade-off or violation in the design doc or ADR.
- Keep one fact one home: contracts live in headers, behaviour in tests, current design in `.ai/design/`, history
  in `.ai/decisions/`, open work in `.ai/backlog/`, and live traps in `.ai/memory/`.
- New documentation under `.ai/**` and `.github/**` is written in English.
- Never silence, skip or relax a gate to get green; gates and exceptions follow `.github/copilot-instructions.md`
  → Quality Gates.
- After changing `.ai/` documentation, update `.ai/README.md` when files are added or removed and run:
  - `python3 scripts/check_ai_docs.py --strict`
  - `python3 scripts/check_design_docs.py`
  - `python3 scripts/check_cross_refs.py`
  - `python3 scripts/check_doc_symbols.py`
  - `python3 scripts/check_public_docs.py`
- Keep temporary files outside the repository (for example `/tmp/opencode`).

## Build and test

Use the existing CMake build tree under `build/` when present; do not create new build artifacts in the source tree.
Check the module's `.ai/memory/` page for module-specific verification commands, and run the narrowest relevant test
target before broader suites.
