# appfw plugin-system backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
| --- | --- | --- | --- | --- |
| T3 | File copying at install time | Installation copies the plugin library (and its private files) into place instead of registering a path. | A plugin must be installed from a non-path source (an archive, a download), or the build path must not survive on the target machine. | `../design/appfw-plugin-system.md` §9.2 |
| T4 | Product id agreed by build and app | One source for the product id: the build already defines `VN_PRODUCT_ID`, the app sets `AppConfig::product_id`, and a mismatch only shows as "shared plugins only". A generated header or a configure-time check can turn the mismatch into a build error. | A third front end must set the id in both places, or a mismatch reaches a user. | `../design/appfw-plugin-system.md` §9.2 |
