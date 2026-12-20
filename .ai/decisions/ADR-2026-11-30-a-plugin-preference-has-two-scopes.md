# ADR-2026-11-30: a plugin preference has two scopes and records disabled names

- Status: accepted
- Date: 2026-11-30
- Related: `../design/appfw-plugin-system.md` 2.1 / F3 / R13 / T17, `../design/appfw-app-hosts.md` 2.6 / R25 / §6.19, `ADR-2026-11-29-plugin-domain-is-its-root.md`

## Background

The user's plugin preference is one configuration array, `plugins.disabled`, and the configuration file lives in the
shared product data directory - the one every front end of one install reads. Disabling a shared plugin from the CLI
therefore also removes it from the GUI, although the two are different products with different needs. The product's
own policy (`PluginPolicy::deny`) cannot answer this: it is code shipped with the product, not the user's choice, and
`app_shell` is a normal plugin in all three layers.

The trigger is a user who wants a shared plugin in one product and not in the other.

## Options

| Option | Benefit | Cost |
| --- | --- | --- |
| A. Keep one preference for every product | One key, nothing to migrate | The reported defect: a product-scoped question answered for every product |
| B. A per-product key holding DISABLED names (chosen) | The existing value type, key and polarity; the global key keeps its meaning; a product write touches one key | Key count grows with products; a renamed product leaves an orphan key |
| C. One map value `{product_id: [names]}` | One key | The config layer has no map value type; a write rewrites every product's list, so two products writing concurrently lose updates |
| D. Qualified names inside the existing array (`"product/name"`) | No new key | A second grammar parsed out of an identity; a plugin name containing the separator breaks it (`G1`) |
| E. Record ENABLED names per product | Can re-enable per product | Cannot express the trigger at all - the default is already enabled, so an enabled list is a no-op until a global disable exists, and then it is a tri-state store with a precedence rule |

## Decision

Adopt B.

`plugins.disabled` keeps its meaning (every product) and a new key `plugins.disabled.<product_id>` is the same record
narrowed to one product. Both arrays list **disabled** names; absence is "no opinion", which resolves to enabled. That
polarity is the one the tree already speaks (state `DisabledByUser`, the checkbox that asks "is it in the disabled
list", the existing key), and storing the exception rather than the default is what keeps the two keys one concept.

The decision step takes the **union** of the two arrays. The narrow scope only narrows. Recording a per-product
*enable* would let one product undo a global disable, but that needs both polarities in the store and a precedence
rule between them; no consumer asks for it, so it stays a stated non-goal with this ADR as its trigger record.

`setPluginEnabledForProduct(name, enabled)` writes the narrow key for the running product (`PluginManager::productId()`)
and takes no product argument: a process runs one product and cannot know whether another is installed, so writing
somebody else's preference would have no reader. It is refused when the process names no product, for a plugin the
application ships (`BuiltIn`), and when an enable would be overridden by the wide key - the last one returns `false`
instead of storing a preference that cannot take effect, so a checkbox does not snap back.

`PluginEntry::detail` names the scope for `DisabledByUser` ("for this product" / "for every product"), because the
switch a user must undo lives in another product in the narrow case.

The manager dialog writes the narrow preference; its label and message say "for this product".

## Consequences

- Good: two products sharing one data directory can disagree about a shared plugin, which is what "shared install,
  product preference" means.
- Good: no migration. The old key keeps its meaning, an untouched product contributes no key, and the state vocabulary
  and the decision order are unchanged - the user-preference step simply answers the union.
- Bad / cost: `PluginManager` gains two public members and `PluginEntry::detail` gains two wordings (two translated
  strings in the dialog, one per scope). Every product that toggles a plugin through the manager dialog changes
  behaviour from "every product" to "this product" - the intended fix, but a visible one.
- Bad / cost: a product id that is renamed leaves a dead key. Harmless (it names no running product) and cleaned by
  hand or by a future uninstall path (`T14`).
- Trigger (when to reopen): a user must re-enable, for one product, a plugin disabled for every product. Then the store
  grows an enabled-override list and a precedence rule, and this ADR is superseded.

## Evidence

- `PluginManager.cpp`: `productDisabledConfigKey()`, `setPluginEnabledForProduct()`, `PolicySnapshot::isDisabledByUser()`
  (the union) and `isDisabledForThisProduct()` (the detail wording).
- `tests/test_gui/test_gui.cpp`: `ProductDisableIsPersistedApartFromTheSharedPreference` (the product key changes and
  the wide key does not; a foreign product's key is ignored; the enable is refused once the wide key names it) and
  `ProductDisableNamesItsScopeInTheListing` (the two `detail` wordings).
- `PluginManagerDialog.cpp`: the toggle writes the narrow preference and its message names the product.
