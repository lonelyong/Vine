# ADR-2026-12-07: A document type declares what a new one may be told

- Status: accepted (landed with the device-kind catalogue and `create_device` / `create_scene`)
- Date: 2026-12-07
- Related: `../design/appfw-document-model.md`, `../design/apps-product-template.md`,
  `../design/robotstudio.md`, `../backlog/robotstudio.md`

## Background

The shell owns the product's only "new document" entry: `open_document type=<id>` asks the registered type for a
document and makes it current (`app_shell`). A product registers its types and a create factory. That was enough
while a product had exactly one kind of new document.

The robot product needs the opposite: a new device definition states its KIND (manipulator / external axis /
positioner), and a new scene is a second document type that had no factory at all. The reference tool answers this
with a kind catalogue (`VDeviceKindCatalog`: kind, title, icon, `create_new`, `create_from_device`), and its New menu
is one entry per row.

The framework could not express that: `DocumentTypeRegistration::create` was `std::function<Document*()>`, and
`DocumentManager::create(type_id)` carried no values. The device document's factory hardcoded `Manipulator`, and
`open_document type=scene` answered "can only be opened from a payload".

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. A type declares its creation values; `create()` checks them and hands them to the factory (**adopted**) | One new-document path stays (`DocumentManager::create`); the type owns "what a new one can be told"; the same declaration feeds a command's form, a script and the New surface; `create(type)` still means "defaults" | A framework change: one new field on the registration, one new call shape, and a typed-argument check shared with command dispatch |
| B. One document type per kind (`device.positioner`, …) | No framework change | The type id is the document KIND (`device` / `scene`); splitting by device kind turns the registry into an alias of the factory and multiplies titles, icons and openers (`G1`, `G4`) |
| C. Always create a manipulator, then `set_device_kind` | No framework change; the kind is editable later | The kind decides what the definition IS (`<device kind>`, a scanner is not a motion device); the reference creates it once and refuses an unsupported stored kind on open. A "change what I am" edit has no consumer and invents a semantic nobody asked for (`G1`, `G4`) |
| D. A product command builds the document and pushes it into the manager through `open(payload)` | No framework change | `open` means "the user opened this payload"; a source-less creation through it makes `source`, `opened` and the opener table lie. The manager would gain a second entrance for the same act (`G4`, `G6`) |
| E. Let `open_document` declare product parameters dynamically | One command | A command's declaration is static; teaching the shell a product's vocabulary puts the edge the wrong way (`G2`, `G9`) |

## Decision

Adopt **A**:

- `DocumentTypeRegistration::creation` is a `CommandParameterSet` — the vocabulary commands already declare:
  `Choice` with its `choices`, optional with `default_value`, `required` when it must be supplied.
- `DocumentTypeRegistration::create` takes the checked `CommandArguments`; a type that declares nothing receives an
  empty set.
- `DocumentManager::create(const DocumentCreation&)` looks the type up, checks the values against the type's
  declaration with the ONE typed-argument rule (`appfw::checkArguments`, also used by command dispatch), fills
  defaults, and only then calls the factory. A refusal carries the sentence (`CreationResult::reason`).
  `create(type_id)` remains the "defaults" form and refuses a type whose creation declares a required parameter.
- `DocumentTypeInfo::creation` exposes the declaration, so a New surface, a manager panel and a script's help read
  the same fact.
- A command entry can carry the values it always states (`RibbonAction::setCommand(name, arguments)` and
  `executeCommandFromUi(name, arguments)`), so a New entry is one call: "New Positioner" binds `create_device` with
  `kind=positioner` and opens no form. The one dispatch validator still checks them.
- The product's kinds are a catalogue (`kit::deviceKinds()`: id, model kind, factory), so a new kind is one row; the
  scene type had no create factory at all, and gains one that starts an empty workcell.

## Consequences

- The device and scene document types now differ in what they ARE and in what creating one may state: a device
  states its kind, a scene states nothing (it starts empty and grows through its own edits).
- `ROBOTSTUDIO_KIT_ABI_VERSION` moves to 3u: `createDevice(name)` is replaced by the catalogue
  (`DeviceKindInfo`, `deviceKinds()`, `findDeviceKind()`), and the definition's kind is a creation-time fact.
- A scanner is absent from the catalogue rather than refused later: its builder does not exist yet. That gap is
  `RS10` in `../backlog/robotstudio.md`, not a hidden refusal.
- Device and scene remain one view and one command vocabulary; only creation was missing a way to say what the user
  chose.
