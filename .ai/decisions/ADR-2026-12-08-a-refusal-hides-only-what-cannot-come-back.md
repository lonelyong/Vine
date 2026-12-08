# ADR-2026-12-08: A refusal hides only what cannot come back, and the surface says which

- Status: accepted
- Date: 2026-12-08
- Related: `../design/appfw-command-binding.md` 2.12, `../design/appfw-ribbon.md` 2.10,
  `../design/robotstudio.md` 2.41, `../design/robotstudio.md` D17

## Background

The Robot tab carried one entry the open document could never use: `add_link` on a scene, the two imports on a
device. D17 (batch 24) answered that question by deciding applicability is the command's fact, that the framework
greys a refused entry and appends the reason, and that hiding or filtering by document type is a second answer at
the surface level. It also recorded "a tab per document type" as rejected.

The product owner then reported the opposite failure twice: with the two verbs gone from the tab, creating a link
had no visible door at all (batch 39 put `add_link` back), and an entry that stays grey for the whole life of a
document is worse than an entry that is not there - it suggests a condition the user cannot reach.

So the question is not "hide or grey" but **which refusal deserves room on the surface**.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. D17 as written: every refusal greys | one rule, one place, the reason is always visible beside the entry | a refusal that cannot change occupies the page for the document's life, and reads as "this could work" |
| B. Hide on any refusal | a permanently clean page | an entry disappears and returns while the user works: a busy gate, a selection, a view opening - the ribbon becomes a live availability display |
| C. The surface chooses the presentation (`Disable` / `Hide` / `Ignore`), and the framework hides only a refusal the item's target cannot outlive | the page keeps what applies; the reason stays reachable; the surface decides what its entry names; no document-type table anywhere | a hidden entry has no inline explanation; the "cannot outlive" list is the framework's and must grow only with a consumer; the page moves when a group leaves |

## Decision

Adopt **C**:

- A command item states how a refusal is presented: `CommandRefusalPolicy::Disable` (grey with the reason, the
  default), `Hide` (off the surface), `Ignore` (the surface owns its state and the binding writes nothing). A ribbon
  group states it once for its entries, and a button added later inherits it.
- The framework decides WHICH refusals may be hidden: only those the item's current target cannot outlive. Today
  that is exactly `WrongDocumentType`; `NeedsDocument`, `NeedsView`, `NotInteractive`, `NotApplicable`, `Unavailable`
  and the user's `Disabled` preference keep greying, because a click, an Open or a re-enable removes them.
- The judgement is read from the command's own declaration (`CommandRequirements`), never from a table on the
  surface: a command that learns to accept another document type appears again with no edit.
- A group with no shown item hides itself, so a title band never outlives its entries.
- D17 is rewritten to keep its two surviving clauses - **no surface-level document-type table** and **no tab per
  document type** - and drops the blanket "hiding is wrong".

## Consequences

- **Good**: a group that names another document's subject stops occupying the page; the reason is still one palette
  query away (`show_commands` lists the whole catalogue and keeps the refusal); a surface that paints its own state
  has `Ignore`; the rule lives once, in the binding.
- **Bad / cost**: a hidden entry explains nothing where it is missing, so discovery of "this product can also edit
  devices" moves to the palette and the Backstage New / Open pages; the page re-flows when a group leaves; the list
  of settled refusals is the framework's own and must not grow by guesswork.
- **Not decided here**: a tab per document type stays rejected (`D17`): it duplicates `reload_document`, leaves no
  editing page while no document is open, and makes the tab strip itself depend on the selection.
- How document-type-aware shells behave elsewhere is the analogy, not a requirement: their command surfaces are
  filtered by the current context while the complete command list stays reachable - the same division this ADR draws
  between the ribbon and the palette.
