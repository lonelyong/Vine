# appfw selection backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
|---|---|---|---|---|
| T1 | Selection-domain command and CLI entry | A declared command wrapping `SelectionDomains::setActiveSelectionDomain()` so the console/script can switch a view's selection domain and a command item can bind checked state; per-product parameter choices come from the offered option table | A user asks to drive the selection domain from the console/script, or a command-bound surface needs checked state for it | `../design/appfw-selection.md` §9.2 |
| T2 | Persisted preferred selection domain | A per-user or per-product remembered default applied to newly opened documents, separate from the per-view active domain | A user asks a newly opened document to start at the last-used domain instead of the product default | `../design/appfw-selection.md` §9.2 |
