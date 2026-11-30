# appfw plugin-system backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

## 1. Actionable Now (No Trigger)

(none)

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
| --- | --- | --- | --- | --- |
| T1 | Plugin classes in the framework namespace | `app_shell` and `test_plugin` declare their plugin and command classes in `vn::appfw`, so a reader cannot separate a plugin's own vocabulary from the framework's (`demo_plugin` uses `vn::demo`, `model_viewer` uses `vn::model_viewer`). The classes are module-local and no code outside the plugin names them, so the rename to `vn::app_shell` / `vn::test_plugin` changes no behaviour. | The next functional edit to either plugin's class list - the rename rides that batch instead of becoming a batch of its own. | `../design/appfw-plugin-system.md` §9.2 |
| T2 | Per-plugin library subdirectory | A plugin's private dependencies live in a directory of its own; the install RPATH is already reserved for it. | A plugin ships a private dependency that cannot live beside the shared plugin roots. | `../design/appfw-plugin-system.md` §9.2 |
| T3 | File copying at install time | Installation copies the plugin library (and its private files) into place instead of registering a path. | A plugin must be installed from a non-path source (an archive, a download), or the build path must not survive on the target machine. | `../design/appfw-plugin-system.md` §9.2 |
| T4 | Product id agreed by build and app | One source for the product id: the build already defines `VN_PRODUCT_ID`, the app sets `AppConfig::product_id`, and a mismatch only shows as "shared plugins only". A generated header or a configure-time check can turn the mismatch into a build error. | A third front end must set the id in both places, or a mismatch reaches a user. | `../design/appfw-plugin-system.md` §9.2 |
