# appfw status bar backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T1 | Persisted status-bar user visibility and reorder | Persist per-item user visibility (and eventually reordering) by stable id across sessions and re-adds; the right-click visibility menu itself landed in F7 but lives in memory only | A user or product asks for show/hide or order choices to survive a restart | `../design/appfw-status-bar.md` §9.2 |
| T2 | Overflow drawer for space-hidden items | A dedicated "more" drawer listing items hidden only by width; automatic whole-item overflow hiding by priority landed in F8 | A product needs direct access to space-hidden items at a fixed narrow width, or many right-side tools accumulate | `../design/appfw-status-bar.md` §9.2 |
| T3 | Command-backed status-bar item binding | `StatusBarItem` (or its content) derives enabled / tooltip / checked / hidden from a `CommandBinding`-style command entry, like a ribbon button, for drafting-style toggles | Two or more status-bar tools are command toggles, or a status item must grey/check itself from a command | `../design/appfw-status-bar.md` §9.2 |
| T4 | Terminal or pinned edge policy for a status item | An explicit policy that keeps an item at a fixed edge of its side when role/id placement cannot express the order | A contributor needs a fixed-edge item that role/id placement cannot express | `../design/appfw-status-bar.md` §9.2 |
