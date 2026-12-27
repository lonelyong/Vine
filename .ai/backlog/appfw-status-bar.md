# appfw status bar backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T1 | Persisted user status-bar configuration | Show/hide and reorder items by stable id through a status-bar context menu, persisted as a user preference; `setItemVisible()` is only the programmatic form today | A user or product asks to hide/reorder status-bar items or to preserve that choice across sessions | `../design/appfw-status-bar.md` §9.2 |
| T2 | Overflow and grouping for many right-side tools | A "more tools" overflow menu or grouping rule when the right zone cannot show every registered item at the window's minimum width | The right zone cannot show its registered items at the minimum window width, or a second product contributes right-side items | `../design/appfw-status-bar.md` §9.2 |
| T3 | Command-backed status-bar item binding | `StatusBarItem` (or its content) derives enabled / tooltip / checked / hidden from a `CommandBinding`-style command entry, like a ribbon button, for drafting-style toggles | Two or more status-bar tools are command toggles, or a status item must grey/check itself from a command | `../design/appfw-status-bar.md` §9.2 |
| T4 | Terminal or pinned edge policy for a status item | An explicit policy that keeps an item at a fixed edge of its side when role/id placement cannot express the order | A contributor needs a fixed-edge item that role/id placement cannot express | `../design/appfw-status-bar.md` §9.2 |
