# The product template: how a Vine application is composed

> **Status**: living
> **Last verified**: 2026-12-30
> **Scope**: the composition contract for a product root under `src/apps/<id>/` - its declaration, its front ends, the product library, the content plugin, the contributions it makes to the shared shell and the test seams it must provide. This page is the norm: a product follows it, and MeshStudio is the reference implementation that proves the rules compose (`vntest` is the second consumer). It excludes the framework's host contract (`appfw-app-hosts.md`), each product's business and algorithms (`meshstudio.md`), and the inner design of the shell's components.
> **Sources**: `src/apps/common`, `src/apps/meshstudio/`, `src/apps/vntest/`, `cmake/VineProductHelper.cmake`, `cmake/VinePluginHelper.cmake`, `tests/test_meshstudio`, `tests/test_gui`, `tests/test_cli`.
> **Backlog**: `../backlog/meshstudio.md` (M5, the editing session), `../backlog/appfw-*.md`

## 1. Overview

### 1.1 Problem and background

MeshStudio is the first product that is complete in every direction: a GUI front end, a console front end, a product
library, a content plugin, a document type, a view, panels, ribbon and Backstage contributions, and three test seams.
`robotstudio` and `brepstudio` have since been built from this template (`brepstudio` includes both a GUI and a
console front end), and the next application is expected to be built from the same shape rather than from a new
framework.

Two different things were being copied as one:

- The **business** - mesh operations, `MeshDocument`, the view and the panels. That is MeshStudio's own vocabulary and
  must be replaced by the next product's vocabulary.
- The **mechanism** - the product manifest, the boot sequence, the plugin registration order, the capability guards,
  the document session and the test seams. That is the same for every product and must be reused, not copied.

Before this page, the mechanism was only half-extracted. `AppConfig` was already the single product manifest, but every
GUI `main.cpp` repeated the compiler row, the splash switch, the about logo, the crash handler and the log sink, and
every console `main.cpp` repeated the pre-boot `version` / `help` protocol, the crash handler, the log level and the
exit-code mapping. The two copies had already drifted: one GUI used the product id as the crash report name and the other
used the process name; only one GUI had the boot-timing probe.

### 1.2 Goals

- One product declaration: `AppConfig`, filled by `apps::productConfig()` from the shared identity unit, read by both
  front ends and by every about surface.
- Two thin front ends: each `main.cpp` states only what its own front end is and calls one boot function.
- One product library: the business is a compiled image every front end and every suite links.
- One content plugin pattern: register the document surface in every host, build GUI contributions under capabilities,
  declare commands by name.
- Contributions through the shared shell, by id and role, never by a copy of the shell.
- The document session is named as a product responsibility, with its contract stated once and its gap tracked in one
  place.
- Three test seams: the library headless, the shell with widgets, the installed binaries through CTest.
- One conformance checklist (F10): a new product is reviewed against the same list, and every item names the gate or test
  that proves it - "follow the template" is evidence, not resemblance.

### 1.3 Non-goals

- No project generator or `create-app` command. The directory shape and this page are the template; a generator would be
  a second shape nobody keeps in step (`G8`).
- No second product manifest beside `AppConfig` (`G1`).
- No framework base class called `Product`. The framework owns hosts, plugins, documents and commands; the app-support
  unit owns the conventions of an installed product (`G2`).
- No second command system, plugin system, shell, ribbon or Backstage for a product (`G1`, `G8`).
- No business or algorithm policy in this page; those belong to the product's own design page.
- No hot reload and no per-product copy of a shared plugin (`appfw-plugin-system.md`).
- No window or session persistence until a product asks for it (`G8`).

### 1.4 One-paragraph conclusion

**A product is one directory, one `AppConfig` declaration, two thin host leaves, one product library and one content
plugin; the framework runs the application, the shared shell draws the frame, and the product contributes content and
commands by id, role and capability.**

```mermaid
flowchart LR
    M[AppConfig<br/>identity + host + splash] --> G[GUI front end<br/>runGuiFrontEnd]
    M --> C[Console front end<br/>runCliFrontEnd]
    G --> S[Shared shell<br/>app_shell]
    G --> P[Content plugin]
    C --> P
    P --> L[Product library]
    P --> D[Document type + openers + view]
    P --> X[Commands]
```

```text
src/apps/<id>/
    CMakeLists.txt          vn_begin_product(<id>)      the id, stated once ([PACKAGE <Name>] for its SDK)
    kit/                    product library              the algorithms, no GUI
    gui/main.cpp            runGuiFrontEnd               one declaration + one call
    cli/main.cpp            runCliFrontEnd               one declaration + one call
    plugins/<short-name>/   content plugin               registration + commands
```

## 2. Design Points

### 2.1 A product is a composition, not a framework layer (G1, G5, G12)

- **What**: `src/apps/<id>/` is the product root. `vn_begin_product(<id>)` states the id once and hands it down as the
  build variable `VN_PRODUCT_ID`; `vn_add_product()` builds a front end from the inherited id, and `vn_add_plugin()`
  installs a content plugin under `plugins/vine/<id>`.
- **Why**: the ownership of a front end and of a content plugin is a fact about a directory, not a string repeated in
  three build files. The installed layout and the source layout are the same split: `src/apps/<id>/` is
  `plugins/vine/<id>/` plus that product's executables (`appfw-app-hosts.md` §2.16).
- **Boundary**: a product composes; it is not another layer of the framework. Its libraries live beside the product
  (`src/base`, `src/viz`, ...); its front ends and its own plugins live beneath the root. A product that every other
  product loads is a shared plugin under `src/plugins/`, not a product.

### 2.2 The product manifest is `AppConfig`, and the app-support unit fills what every product shares (G1, G3)

- **What**: `apps::productConfig(ProductIdentity)` returns the `AppConfig` every front end of a product shares:
  process name "Vine", the build's version, copyright, licence, project links, credits, the standard build facts, the
  startup-frame title/subtitle (from the identity's display name and description), and the application mark. A front
  end supplies its display name, description, product id (read from the build, never written again) and its primary
  and optional dark-colourway mark resource paths (`app_icon`, `app_icon_dark`); `productConfig()` maps them to
  `AppInfo::logo` / `AppInfo::logo_dark`
  or leaves them empty when no mark is declared (the framework's built-in mark then applies at read time, see
  `appfw-app-info.md` 2.5). A product appends its own `AppInfoRow`s if it has extra about facts.
- **Why**: the manifest already exists; a second `Product` struct would be a second answer to "what is this
  application" (`G1`). The repeated rows had already drifted between the two GUI mains, which is the cost a shared unit
  removes rather than checks. One mark in `AppInfo` feeds the window icon, the default startup-frame logo and the about
  logo, so those surfaces and the executable icon cannot show different identities.
- **Boundary**: the framework owns `AppConfig`, the application lifecycle, the mark resolver and `GuiApplication`'s
  installation of the window/splash marks; `src/apps/common` owns the conventions every installed product shares; a
  product owns its name, description, mark artwork, splash switch, `Render` declaration and any extra about facts.
- **Mark artwork, one source per product**: a GUI product keeps the primary artwork at `gui/res/<id>.svg` and its
  optional dark-background colourway at `gui/res/<id>-dark.svg`, and every other copy is derived from the primary:
  - the GUI target compiles each shipped mark as a Qt resource under `/app` (`gui/res/app.qrc`, aliases matching the
    file names), registered before any plugin loads;
  - the Windows executable icon `gui/res/<id>.ico` (embedded through `gui/res/app.rc`) is generated from the primary
    SVG with `tools/vnicon`, carrying the standard nine-image set (16, 20, 24, 32, 40, 48, 64, 128, 256; the 256 entry
    PNG-compressed, the rest 32-bit DIBs). `vnicon` renders each entry from the SVG at a supersampled resolution with
    antialiasing and smooth downsampling, measures the mark's ink and fits each entry centrally to 98 % of its square
    (1 % transparent padding per side), guaranteeing a full-size Explorer/taskbar icon (`check_icons` rejects an ICO
    entry whose ink fills less than 97 % of its canvas);
  - the content plugin's `VN_DECLARE_PLUGIN` identity icon is the same primary SVG: `vn_product_mark_header(target
    <Prefix>)` reads `gui/res/<id>.svg` at configure time and generates a per-product `<Prefix>.hpp` with the SVG as a
    string constant, so the plugin holds no second hand-copied artwork.
- **The identity glyph family**: every mark (products and the framework's built-in `src/fw/appfw/res/marks/`) is a
  256 x 256 SVG drawn as a desktop glyph, not a launcher tile: transparent background; only `<path>` / `<circle>`
  shapes, optionally grouped; flat opaque fills/strokes in the product hue with a few tonal steps; and ink filling
  about 98 % of the canvas's larger dimension (about 250 of 256 units), centred with a hairline margin, so the same SVG
  renders full-size directly through the framework's vector SVG icon engine (`appfw-icons.md`) for the window/taskbar icon and matches the executable
  `.ico`. In-app surfaces request their own slot size (the ribbon title mark uses a 16 px icon inside SARibbon's 1 px
  padding per side), so artwork never carries in-app optical padding. The mark sits directly on light and dark surfaces
  without a tile or rim. The primary mark is the theme-neutral
  window/taskbar/executable icon; the optional `-dark.svg` is its dark-background colourway for in-app identity
  surfaces (ribbon title mark, startup frame, about page) and may change only fill/stroke colours, never geometry.
  `scripts/check_icons.py` (CTest `check_icons`) enforces the flat transparent-glyph construction, the primary /
  dark pair identity, the `app.qrc` aliases, the `app.rc` line and the `.ico` size set.

### 2.3 A front end is a declaration plus one boot call (G3, G7)

- **What**: `apps::runGuiFrontEnd(config, argc, argv)` installs the crash identity, builds the GUI application, installs
  the console and daily-file log sinks under `<data>/logs/<product-id>.log`, installs the `VN_BOOT_TIMING` probe and
  runs the loop. `apps::runCliFrontEnd(config, argc, argv, product_actions)` keeps the product-facing call and delegates
  to `appfw::runCliFrontEnd()` (`appfw-cli.md` 2.6), passing a `CliProcessHooks::prepare` callback that installs the
  product crash identity only; the framework answers pre-boot queries/product-action help, validates/parses/renders
  declared actions, installs console logging before an action or host, builds the console host and maps results to
  `CliExitCode`.
- **Why**: the boot is a sequence of five steps with an order that matters (crash before Qt, log after the data
  directory, pre-boot answers before any host). Two copies of an order are two places a future step can land in only
  one front end (`G7`: the complexity is absorbed once instead of handed to every product).
- **Boundary**: the helper is the default, not the only shape. A product with genuine boot work either subclasses the
  host leaf or writes its own `main` and states why; the framework itself still owns `run()` and the startup phases.

### 2.4 The business is a product library (G2, G10, G12)

- **What**: `meshstudio::Kit` (`src/apps/meshstudio/kit`) holds the mesh algorithms, is marked `VN_HOST_SHIPPED`,
  installs into `lib/`, and is linked by the content plugin, both front ends and `test_meshstudio`. It links
  `vn::Models` and `vn::MeshIO` (plus `vn::Geom` privately) and no `vn::Appfw`: the document type is the plugin's
  own header, because a document type is a registration only its plugin can make.
- **Why**: a plugin is a `MODULE`; no other image can link it, so an algorithm inside one exists only through plugin
  registration. A product library is one compiled image with one ABI, testable without a window. The decision and the
  rejected alternatives are `../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md`.
- **Boundary**: the library is not a framework SDK module - it never joins `VineTargets`, because that set is what
  every consumer of the framework receives. A product with out-of-tree consumers publishes the product's ONE package
  instead: the root names it (`vn_begin_product(<id> PACKAGE <Name>)`), every library `vn_add_library` declares in the
  subtree joins `<Package>Targets`, and the package is generated at the end of the root - headers under `sdk/` (also
  what the documentation and comment gates read), installed into `include/<package-lower>/`, exported as
  `<package-lower>::<Name>` under `lib/cmake/<Package>/`, with an ABI constant in each library's global header, and a
  config that finds `Vine` first (§2.9, `C4`). The namespace is the package name lower-cased (`MeshStudio` ->
  `meshstudio`), so a product's targets, library file prefix, include root and C++ namespace are one name, and two
  product packages can never collide in it (`ADR-2026-12-04-a-package-names-its-own-targets`). One package, not one
  per library: a consumer asks for the product, and a second library arrives without a second `find_package`.
  `vn_add_library` states both modes in ONE place: a library inside a product root joins the product's export set, a
  framework module joins `VineTargets`, and a library under `src/apps/` with no product root is a configure error. The
  owner also leads the REAL target name (`vnModels`, `meshstudioKit` - the library file's base name), while
  `<owner>::<Name>` is the alias and the exported name, so two products may each own a `Kit` in one build graph. It
  states no GUI type; a suite drives it headless.

### 2.5 The content plugin registers; commands declare (G4, G9)

- **What**: `MeshStudioPlugin::load()` registers the document type, the openers, the view and the commands, then
  installs the panels, the ribbon tab and the Backstage pages. Each command is a `Command` subclass registered with
  `VN_DECLARE_COMMAND`, carrying its name, parameter declaration and requirements; every surface binds the command name.
- **Why**: the document type, its openers and its commands are one artefact - the product's meaning. A command's name
  is already its identity, its enabled state comes from its requirements, and its parameters come from its declaration,
  so a button, a Backstage item and a CLI argument all read the same fact (`appfw-command-arguments.md`).
- **Boundary**: a new operation is one function in the library plus one command class; no central list is edited. The
  plugin registers; it does not own the operation. The general rule and the test that proves the split are
  `appfw-command-manager.md` 2.10.

### 2.6 The shared shell owns the frame; the product contributes by id and role (G2, G4, G6)

- **What**: `GuiApplication` builds the main window and the default document host; `app_shell` contributes the shell's
  Render/Plugins/Help tabs, the Backstage, the console dock and the open/save/close document commands. A product
  declares `app_shell` as a plugin dependency and contributes:
  a ribbon tab placed after `vine.tab.render`, and Backstage pages of its own with a role (such as `New` or `Export`)
  and a provider name so `removePages(provider)` withdraws exactly its own pages. The standard `Open` and `Save`
  pages belong to the shell (`app_shell::FilePages`): the Open page is ONE file-first entry (some readable format
  with a file suffix exists) bound to the framework's open flow `open_document` with no fixed values - the shell's
  `OpenDocumentForm` presents the file picker with `openFilters(documents)` and the picked file's suffix resolves
  the format and its type through `readerForOpen(documents, source, {}, {})` - and the Save
  page exists from the save facts derived from the registered formats (`can_save` + `save_extensions`,
  `appfw-document-model.md` 2.12); `save_document_as` passes the type's writable formats as the dialog's named
  filters. A product states those facts by registering its document type (with its optional `content` callback)
  and its formats instead of contributing those pages.
- **Why**: the shell is the frame every product shares; copying it would fork the menu, the document host and the
  command UI. Placement by id/role means a product never depends on load order, and a page's provider is the identity a
  reload uses to withdraw it (`appfw-backstage.md` §2.9 / F13).
- **Boundary**: the GUI application owns the frame and the default document host (`GuiApplication` builds it; the shell
  composes its menus and panels around it); the product owns its content. A host without a main
  window builds no frame and reaches the same commands through `CommandManager`.

### 2.7 A capability decides what a plugin builds, not a window cast (G4, G6)

- **What**: a plugin branches on `Application::hasCapability(HostCapability::Widgets)` for panels, ribbon and Backstage,
  and on `Render` as well for a view that creates a `RenderControl`. The document type, the openers and the commands are
  registered in every host. Inside a capable host, `MainWindow::current()` is still checked because a test may have no
  window; it is a runtime detail, not the capability test.
- **Why**: a console host must keep the commands (they are the product's headless half), while a view has no widget to
  live in. The capability is the declared fact; a cast to `GuiApplication` or a window test is a convention that cannot
  be listed or evaluated before load (`appfw-app-hosts.md` §2.4).
- **Boundary**: the product declares `Render` in its GUI `main` because a `QApplication` says nothing about a backend;
  the leaf adds `Widgets`. A product without a backend declares `Widgets` only.

### 2.8 The document session is a product mechanism (G1, G4)

- **What**: the document type owns the session: content, its own `changed` signal, `isDirty()`, `commitChange()` after
  a successful in-memory change, a `DocumentSource` naming where it was opened, an undo stack of shallow models
  (shared meshes, O(#entries)), and a `canClose()` that refuses while dirty. The framework supplies the half every
  editable type repeats - `appfw::ContentDocument` holds the dirty flag, the `changed` signal, the `commitChange` /
  `adoptContent` verbs and the `markSaved()` override (`appfw-document-model.md` 2.4) - while the content, the undo
  stack and the close policy stay the type's; the source and the format are the manager's record, and the manager's
  `save()` writes through the type's `content` callback and a registered format's `write` (`appfw-document-model.md`
  2.6). The shell's `save` and `close_document` commands act on whatever `Document` the dispatch resolved; they add no
  policy of their own.
- **Why**: the framework owns identity, lifetime and the open set; the type owns content, saving and undo. Putting the
  session in the shell would make every document type adapt to one editor policy, and putting it in a command would
  duplicate the document's state (`appfw-document-model.md` §2.1).
- **Boundary**: this is the contract a product with an editable document follows; a product whose documents are
  read-only states that instead. The reference implementation is `partial` (`F7`): `MeshDocument` has open through
  its registered formats, content change, dirty, save/save-as and export today, while undo and a refusing
  `canClose()` (with a product close question) are `M5` in `../backlog/meshstudio.md`. A product that has not landed
  that batch states the same gap rather than claiming a complete session (`P6`).

### 2.9 Tests read the library headless and the shell with widgets (G11)

- **What**: `test_meshstudio` links `meshstudio::Kit` and drives the algorithms without a window - and without
  `vn::Appfw` on its link line, which is what proves the split is a boundary rather than a directory. `test_gui`
  compiles the product plugin's sources (the plugin is not `dlopen`ed in-process; that also brings the plugin's own
  `MeshDocument` header) and drives the ribbon, Backstage, panels, selection and framing. `test_cli` runs an in-process console host
  against the real plugin tree, and the CTest smokes run the installed binaries and assert the product's command set,
  version line and plugin layout.
- **Why**: a business bug must fail without a display, and a surface bug must fail without a real device; one suite for
  both hides which half broke. The plugin sources are compiled into the GUI suite because the product plugin's view
  needs the shell's event loop, and `dlopen` would make the failure a plugin-load diagnosis instead of a test.
- **Boundary**: a test links the library, never a copy of an algorithm; a fixture that needs a window uses the GUI
  suite, and a headless fixture uses `vn::Appfw` without `Widgets`.

### 2.10 A product's name is its directory; build target names are a separate namespace (G1, G10)

- **What**: the product id names the plugin domain, the executable file and the data folder. The build's CMake targets
  are a separate namespace: a front end keeps the target its `CMakeLists` created, and `vn_add_plugin()` returns a
  target named `vn_plugin_<short_name>` while the module file keeps the plugin's name (`<short_name>` plus the build's
  debug postfix). A consumer uses the returned variable; it never spells the plugin's short name as a build target.
- **Why**: the ninja generator publishes a file alias for every output basename, so a target spelled like the product's
  executable (`meshstudio`) is shadowed by `bin/meshstudio`: `ninja meshstudio` builds the executable and leaves the
  plugin stale. The prefix makes the two spellings distinct by construction, and both build helpers refuse a product id
  or a front-end `NAME` that starts with the reserved prefix, so the overlap cannot return through a new product.
- **Boundary**: the short name stays the plugin's identity - module file, private directory, `PluginInfo::name` and the
  domain under `plugins/vine/<id>`; only the build target carries the prefix. A script that builds one artefact names
  the plugin target (`vn_plugin_<short_name>`) or the executable (`<id>`), never a shorthand that could mean both.

### 2.11 A product extends by registering; the load order carries the contract (G1, G4, G9)

- **What**: every thing a product adds is one registration, keyed by the identity a reader already names:

| Contribution | Key | Registered with | Present in | Released by |
| --- | --- | --- | --- | --- |
| Command | command name (also the CLI token) | `VN_DECLARE_COMMAND`; the plugin context flushes the module's queue | every host | process lifetime |
| Document type | type id (`mesh`), with its creation declaration | `DocumentManager::registerType` | every host | process lifetime |
| Opener | payload type, then priority | `DocumentManager::registerOpener<T>` | every host | process lifetime |
| View | document type id | `DocumentViewRegistry::registerView` | a GUI host that declares `Render` | process lifetime |
| Dock panel | panel id (`<product>.dock.<name>`) | `DockPanelManager::createPanel` / `addPanel` on the window (a duplicate id, a missing window or an area that is not one side is refused) | `Widgets` | `removePanel` (a closing panel may veto), otherwise the window |
| Ribbon tab | tab id (`<product>.tab.<name>`) | `RibbonBar` placement by id and role | `Widgets` | process lifetime |
| Backstage page | role + provider id (`<product>`) | `Backstage::addPage` / `addItem` | `Widgets` | `removePages(provider)` at unload |
| Status bar item | item id (`<product>.statusbar.<name>`) with translated title, role, side, provider (`<product>`), overflow priority and one content `Control`; the framework's `SelectionDomains` ability feeds the shared selection presenter | `StatusBar::addItem(StatusBarItem*, placement)` on the window (`appfw-status-bar.md` 2.2-2.12); views that switch selection domains derive `gui::SelectionDomains` (`appfw-selection.md` 2.10) | `Widgets` | `removeItems(provider)` / `removeItem(item)` at unload, then delete item and content wrappers |
| Settings | item key | `ConfigRegistry::addItem` | every host | `removeItemsForPlugin(owner)` |
| Translation catalogue | context id | `vn_add_translations` at build; the loader installs it before `load()` | every host | the loader, with the plugin |

- **Load order**: the document surface first (type, then openers, then commands), then the widget contributions under
  `Widgets` (view under `Render`, then panels, ribbon, Backstage and status bar items). The order is a dependency, not
  a style: a ribbon button and a Backstage entry bind a command name, and an opener names a type id, so both must exist
  before the surface that names them is built. A console host stops after the surface and reaches the same commands
  through `CommandManager`.
- **Why**: `G1` - one extension point per concept, keyed by the identity a reader already names; `G4` - adding a command,
  panel, page or format is a registration, not a new callback shape on the core; `G9` - the next format, operation or
  surface lands beside the existing ones without editing the shell.
- **Boundary**: host registries are process-lifetime (`appfw-plugin-system.md` R4): `unload()` releases what the plugin
  owns - the Backstage page wrappers and their actions, so `removePages(provider)` gives the widgets back first - and it
  does not undo a registration. A product that needs a different frame, a second command system or a different document
  model is asking for a framework change, not extending the template.

### 2.12 A product's vocabulary is a catalogue, and its surface reads it (G1, G9)

- **What**: when one concept has several buildable variants (device kinds, export formats, template families), the
  product keeps ONE table of rows - identity, the model value, how one is built - in its library, and every surface
  (a New menu, a command's choice list, the document factory) reads that table. The library is headless, so the UI
  text is the surface's: one switch turns each row's identity into a translated title, and a test fails when a row has
  no words.
- **Why**: the alternative is the same list written three times - in the factory, in the menu and in the command's
  choices - and the three drift the first time a variant is added (`G1`). A new variant then costs one row and no
  surface edit (`G9`).
- **Boundary**: the catalogue is a CLOSED set: a variant the product cannot build is absent rather than offered and
  refused later. The type's creation declaration (`appfw-document-model.md` 2.5) and the catalogue are the same list
  seen from the two sides - what may be asked for, and what can be answered.
- **New entries are one call**: a menu entry binds its command together with the values it always states
  (`RibbonAction::setCommand(name, arguments)`), so "New Positioner" opens no form; the same command still opens its
  declared form from the palette, checked by the same validator.

## 3. Features

### 3.1 Feature Index

| # | Feature | Behaviour | Status |
| --- | --- | --- | --- |
| F1 | Product declaration | `AppConfig` from `apps::productConfig()`; front ends add display name, description, id, mark resource paths, splash and `Render` | landed |
| F2 | GUI front end | `apps::runGuiFrontEnd()` installs crash/log/probe and runs the GUI host | landed |
| F3 | Console front end | `apps::runCliFrontEnd()` supplies the product crash hook and delegates to `appfw::runCliFrontEnd()` (pre-boot, declared actions, console log, host) | landed |
| F4 | Product library | `meshstudio::Kit` is the one image the plugin, both front ends and the suites link | landed |
| F5 | Content plugin | registers the document type, openers, view, panels, ribbon, Backstage and commands | landed |
| F6 | Shell contributions | ribbon tab by id, Backstage pages by role and provider | landed |
| F7 | Document session | the document type owns source, save, undo and a refusing close; the reference implements open, change, dirty and export today | partial |
| F8 | Test seams | core suite, GUI suite, installed CLI smokes | landed |
| F9 | Capability guards | document surface in every host; view/panels/ribbon/Backstage under `Widgets` / `Render` | landed |
| F10 | Conformance checklist | one list a new product is reviewed against; each rule names the gate or test that proves it | landed |
| F11 | Extension points | registrations keyed by command name, type id, panel id, tab id and page role/provider, in the load order of 2.11 | landed |
| F12 | Product catalogue and New entries | one table of buildable variants the library owns; the New surface and the creation declaration read it, and a new variant is one row | landed |

### 3.2 F1 Product declaration

- **Behaviour**: `apps::productConfig()` fills the process identity, version, legal text, links, credits, the startup
  title/subtitle, the application mark (`AppInfo::logo` / `logo_dark`) and the standard build facts; `ProductIdentity`
  carries the display name, description, the build's product id and the optional mark resource paths. A GUI front end
  sets `config.splash.enabled` and `config.host.capabilities = HostCapability::Render`; its GUI target compiles the
  mark resource and executable icon alongside `main.cpp`.
- **Constraints**: `C1`, `C2`, `N1`.
- **Requirements**: `R2`.
- **Acceptance**: `T1`, `T2`, `T3`.
- **Caveats**: `P3`.

### 3.3 F2/F3 Front ends

- **Behaviour**: `runGuiFrontEnd()` installs the crash identity, creates the GUI host, installs the file log and the
  boot-timing probe and returns `Application::run()`. `runCliFrontEnd()` delegates to `appfw::runCliFrontEnd()` with a
  product crash-identity hook: the framework answers `version` / `help` and product-action help before any host,
  validates/runs declared product actions before the host and owns console logging, streams and exit codes
  (`appfw-cli.md` 2.6).
- **Constraints**: `C1`, `C3`.
- **Requirements**: `R1`, `R2`, `R3`.
- **Acceptance**: `T1`, `T2`, `T4`, `T5`.
- **Caveats**: `P1`, `P5`.

### 3.4 F4 Product library

- **Behaviour**: `meshstudio::Kit` holds the algorithms; the content plugin and the front ends link it, and
  `test_meshstudio` links it without a window (and without the document layer, which the plugin owns).
- **Constraints**: `C4`.
- **Requirements**: `R4`.
- **Acceptance**: `T6`.

### 3.5 F5 Content plugin

- **Behaviour**: `MeshStudioPlugin::load()` registers the `mesh` document type, its one payload opener and the
  view under `Widgets`/`Render`, builds the info and structure panels, the Edit/Select/View tabs and the Open/Export pages under
  `Widgets`, and lets `VN_DECLARE_COMMAND` register each command. `unload()` withdraws the Backstage pages by provider.
- **Constraints**: `C5`, `C6`, `N4`.
- **Requirements**: `R5`, `R6`.
- **Acceptance**: `T7`, `T8`.
- **Caveats**: `P2`.

### 3.6 F6 Shell contributions

- **Behaviour**: the Edit, Select and View tabs are placed after `vine.tab.render` in that order; the Open and Export
  pages carry a role and the provider `meshstudio`, and their entries bind command names. The shell still owns the Render/Plugins/Help tabs, the About page
  and the console dock.
- **Constraints**: `C7`, `C8`.
- **Requirements**: `R7`.
- **Acceptance**: `T9`, `T10`.

### 3.7 F7 Document session

- **Behaviour**: `open_document type=mesh input=file:<path>` opens a `mesh` document through the type's
  registered formats; `simplify` and `generate_normals` transform it in memory and announce one content change;
  `save_document` / `save_document_as` write through the formats and record the source; `export` writes a new file
  and leaves the document's source alone. The session contract is `C12`: a source, `save` back to it, undo as
  shallow-model snapshots and a `canClose()` that refuses while dirty. The reference has the first half today;
  undo and the refusing close (`M5`) land the rest.
- **Constraints**: `C9`, `C12`.
- **Requirements**: `R8`.
- **Acceptance**: `T11`.
- **Caveats**: `P6`.

### 3.8 F8 Test seams

- **Behaviour**: `test_meshstudio` (library, headless), `test_gui` (shell + product plugin sources), `test_cli` and
  CTest smokes (installed binaries and layout).
- **Constraints**: `C10`.
- **Requirements**: `R9`.
- **Acceptance**: `T2`, `T3`, `T6`, `T9`, `T11`.

### 3.9 F9 Capability guards

- **Behaviour**: the console host loads the same product plugin and reaches the same commands; the view, panels, ribbon
  and Backstage are built only when the process declares `Widgets` (and `Render` for the view). `list-commands`
  reports a GUI-only command as `NotApplicable` with the missing-capability reason in the console.
- **Constraints**: `C5`, `C6`, `N4`.
- **Requirements**: `R3`, `R6`.
- **Acceptance**: `T4`, `T8`.

### 3.10 F10 Conformance checklist

- **Behaviour**: a new product is reviewed against this list, and each item names the rule plus what proves it. A
  deviation is stated where it deviates, with its reason; it is never folded into a copy of this page.
- **Constraints**: `C1`-`C12`.
- **Requirements**: `R9`.
- **Acceptance**: `T12`.

| Item | Rule | Proof |
| --- | --- | --- |
| 1 | one declaration, one id read from the build (§2.2, `C1`, `C2`) | every `main` builds `AppConfig` and holds no version, crash or log code, and the mark paths it states go through `ProductIdentity`; `check_product_ids` |
| 2 | two thin front ends (§2.3) | each `main` states only its front end and calls `runGuiFrontEnd` / `runCliFrontEnd` |
| 3 | one product library (§2.4, `C4`) | the plugin, both front ends and the product suite link the same target |
| 4 | one content plugin (§2.5) | `list-plugins` in both hosts and `list-commands` in the console |
| 5 | capabilities, not window casts (§2.7, `C5`, `C6`) | a console host lists the commands and builds no widget surface |
| 6 | shell contribution by id and role (§2.6, `C7`, `C8`) | the product layout test; items bind command names only |
| 7 | the document session (§2.8, `C12`) | save writes the opened path, a dirty close is refused, undo restores a snapshot |
| 8 | three test seams (§2.9, `R9`) | library suite, GUI suite, installed-binary smokes |
| 9 | build target names (§2.10, `C11`) | the build names the target the plugin helper returned |
| 10 | no second shape (`G1`, `G8`) | the review finds no parallel manifest, command system, shell or plugin loader |

### 3.11 F11 Extension points

- **Behaviour**: a product adds a command, a document type, an opener, a view, a panel, a tab, a page, a setting or a
  translation by registering it under the key in 2.11; the load registers the document surface before any widget
  contribution, and the GUI contributions are installed against the window the load resolved.
- **Constraints**: `C5`, `C6`, `C7`, `C13`, `C14`.
- **Requirements**: `R5`.
- **Acceptance**: `T7`, `T8`, `T9`, `T13`.

### 3.12 F12 Product catalogue and New entries

- **Behaviour**: the library exposes a closed table of buildable variants (RobotStudio: `kit::deviceKinds()`), each row
  carrying an id, the model value and a factory; the document type's creation declaration and the New entries are
  built from it, and the surface supplies the translated titles. A variant the product cannot build is absent from the
  table, so it is not offered and not accepted.
- **Constraints**: `C2`, `C6` (a hidden command contributes no entry).
- **Requirements**: `R5`.
- **Acceptance**: `T14`.

## 4. Public Interface

### 4.1 Product support (`src/apps/common`, in `vn::apps`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `ProductIdentity` | display name, product id, description, optional `app_icon` / `app_icon_dark` resource paths | what differs between two front ends of one product |
| `productConfig` | identity -> `AppConfig` with the shared facts filled | maps the mark to `AppInfo::logo` / `logo_dark` and the identity text to splash title/subtitle; add splash switch / `Render` in the front end |
| `buildFacts` | Qt, compiler and build kind rows | a product may append rows |
| `runGuiFrontEnd` | config + argc/argv -> exit code | crash, host, file log, boot probe, loop |
| `runCliFrontEnd` | config + argc/argv + declared actions -> exit code | product crash hook; delegates framework runner (`appfw-cli.md`) for pre-boot, actions, console log, host, exit codes |
| `meshFileParameters` / `meshFileOutputs` / `meshFileValues` / `meshFileArgumentProblem` / `meshFileSuccess` | shared declared block and typed mapping for a product mesh file action | header-only `CliMeshFile.hpp`; product kit supplies format names and the conversion/operation |
| `KeepChangesAnswer` / `CloseQuestion` / `CloseQuestionTexts` / `makeCloseQuestion` / `askToQuit` | shared product-session dirty close/quit policy: product-owned wording, Qt save/discard/cancel dialog, save-in-place/save-as through `DocumentManager`, repeated-pass quit walk over the open set | `ProductSession` static library; wording stays in each product's translation catalog |

### 4.2 Build contract (`cmake/`)

| Interface | Contract | Notes |
| --- | --- | --- |
| `vn_begin_product` | states the product id once for a product root, and `PACKAGE <Name>` names the package it publishes and, lower-cased, the namespace every target of it lives in | inherited by its subtree; the package is finished at the end of the root |
| `vn_add_product` | builds GUI or console front end from the inherited id | subsystem, executable name, install rule |
| `vn_add_plugin` | builds and installs a content plugin; returns the target `vn_plugin_<short_name>` | product root inherited from `vn_begin_product`; the module file keeps `<short_name>` |
| `vn_product_mark_header` | embeds the product's primary mark artwork (`gui/res/<id>.svg`) as a generated header in the target's build directory | per-product header/symbol name; called by the content plugin so the plugin icon cannot drift from the application artwork (`2.2`) |

A module directory means the same thing for a library and for a plugin, and `cmake/VineModuleHelper.cmake` is where
that is stated once: `sdk/` is the interface (PUBLIC include root, installed, and the file set the documentation gates
read), `include/` and `src/` are the implementation's own PRIVATE include roots (never installed - a plugin's
`<vine/backend_vk/internal/...>` lives in `include/`), and `*.rc` / `*.qrc` are its resources. `vn_add_library` and
`vn_add_plugin` read the same globs and state the same roots, so the two cannot disagree about where a module's
interface ends; they differ only in what they PUBLISH (an export set and an install rule).

### 4.3 The reference product's own interfaces

The product-specific interfaces (`meshstudio::Kit`, `meshstudio::MeshStudioPlugin`, `installMeshStudioRibbon`,
`installMeshStudioBackstage`, `meshstudio::MeshDocument`, `MeshStructurePanel`) are stated in `meshstudio.md` §4. This page
states only what every product has, so one product's vocabulary never becomes part of the template.

## 5. Constraints, Requirements and Invariants

### 5.1 Constraints

- `C1` A front end's `main` states only its display name, description, application mark resource paths, splash switch
  and `Render` bit; version, copyright, licence, links, credits, mark-to-`AppInfo` mapping, build facts, crash handler,
  log sink and boot sequence come from the app-support unit.
- `C2` A product id is read from the build (`apps::kProductId`), never written as a literal in a front end.
- `C3` A GUI product declares `Render`; a console product declares no capability. The leaf adds `Widgets`.
- `C4` A product library is not a framework SDK module: it never joins `VineTargets`, and it carries a dependency set
  of base modules only (no GUI type in its headers). It IS marked `VN_HOST_SHIPPED`, because the host carries the one
  copy in `lib/` (`vn_add_plugin` reads that to give the plugin no private duplicate). When it has out-of-tree
  consumers, the PRODUCT publishes one package: `vn_begin_product(<id> PACKAGE <Name>)` names it, every library of the
  product joins `<Package>Targets`, and the package is finished at the end of the product root (`find_package(<Name>)`;
  headers under `sdk/`, installed into `include/<package-lower>/`, exported as `<package-lower>::<Name>` under
  `lib/cmake/<Package>/`, with an ABI constant in each library's global header - `MeshStudio` -> `meshstudio::Kit` is
  the worked example). The namespace is the package name lower-cased, so the target, the library file prefix, the
  include root and the C++ namespace are one name and two product packages cannot collide
  (`ADR-2026-12-04-a-package-names-its-own-targets`).
  `vn_add_library` reads that scope from the directory (the product root `vn_begin_product` opened), so the call site
  never states it a second time.
- `C5` The document type, the openers and the commands are registered in every host; GUI contributions are created only
  when the process declares the capability they need.
- `C6` A view that creates a render control needs `Widgets` and `Render`; a panel, a ribbon tab and a Backstage page
  need `Widgets`.
- `C7` A product contributes to the shell by tab id / page role and provider; it does not copy, replace or clear the
  shell's own tabs and pages.
- `C8` A ribbon button and a Backstage item bind a command name and carry no logic of their own.
- `C9` A successful in-memory change calls `MeshDocument::commitChange()` exactly once; save and undo are the
  document's, not the shell's or a command's.
- `C10` A test links the product library or compiles the product plugin sources; it never re-implements an operation
  and never asserts a copy of a constant the build owns.
- `C11` A build script or test names a plugin by the target `vn_add_plugin()` returned (`vn_plugin_<short_name>`) or by
  a file path; the short name is the plugin's identity, not a build target name.
- `C12` A document type that reports `isDirty()` also saves to its source, refuses to close while dirty and snapshots a
  shallow model at the start of an `Undoable` command. The reference's `F7` is partial until undo and the refusing
  close (`M5`) land, and a product that has not landed it states the same gap (2.8, `P6`).
- `C13` A plugin's `load()` registers the document surface (type, then openers, then commands) before any widget
  contribution, and passes the window it resolved to the installers; an installer does not look the window up again.
- `C14` A product-owned contribution id carries the product id (`<product>.tab.<name>`, `<product>.dock.<name>`,
  `<product>.statusbar.<name>`, the Backstage provider `<product>`); a command name is the CLI grammar and stays
  unprefixed. A status bar item also sets its `provider` to the contributor id so unload withdraws it by
  `removeItems(provider)`, sets a translated `title` when it should appear in the user visibility menu, sets
  `overflowPriority()` when its survival under width pressure differs from the default (use
  `StatusBarItem::kOverflowPriorityAction` for stable action controls and `kOverflowPriorityReadout` for variable
  readouts), and declares `role`/`side` before `addItem()` (`appfw-status-bar.md` 2.2-2.12).

### 5.2 Requirements

- `R1` `meshstudio-cli version` and `vntest-cli version` print the display name, version and build facts and exit 0.
- `R2` A GUI product's resolved host reports `Widgets` and `Render`; a console product reports no capability.
- `R3` A console host registers every product command and reports a GUI-only command as `NotApplicable` with the
  missing capability as the reason.
- `R4` The product library is one image: the plugin, both front ends and the suites link the same target.
- `R5` A new operation is one library function plus one command class; no surface, dispatch table or CLI grammar is
  edited.
- `R6` `MeshStudioPlugin` builds no view, panel, tab or page in a console host; it registers the same commands there.
- `R7` The Edit tab is placed after `vine.tab.render`; the shell's Open/Save pages and the product's Export page
  are role-ordered, and the product's page is withdrawn by the `meshstudio` provider.
- `R8` `open_document` opens a `mesh` document; `simplify` and `generate_normals` announce one change;
  `export` writes a new file without changing the source; the shell's save writes through the registered formats,
  while undo and a refusing close are `M5`.
- `R9` The three test seams run in CI: the library suite without a display, the GUI suite under the test platform, and
  the installed-binary smokes.
- `R10` The app-support unit links into a front end only; no framework library depends on it.

### 5.3 Invariants

- `N1` `AppConfig` is the only product manifest; no header, command or plugin carries a second copy of the product's
  identity.
- `N2` The crash report and the file log are named after the product id, so the two front ends of one product never
  overwrite each other's files.
- `N3` `version` and `help` are answered before an application exists: no `QCoreApplication`, configuration read,
  data directory or crash handler.
- `N4` A null `MainWindow::current()` inside a widget-capable host means "this process has no window yet" (a test, a
  very early load); it does not mean the host is not a GUI host.
- `N5` `buildFacts()` labels are host data, not framework translation text; a product that localizes them replaces the
  rows, it does not edit the shared unit.

## 6. Caveats and Traps

### 6.1 P1 A new front end copies the old `main.cpp`

- **How it fails**: the copy compiles and looks right, then one front end gains a boot step the other never gets; the
  two drift in crash identity, log location or the version line, and the difference is only found when a report is
  missing.
- **How to detect it**: two `main.cpp` files containing `crash::install`, `initDefault`, `parseCliInvocation` or
  `qVersion()`.
- **How to prevent it**: `main` builds `AppConfig` and calls `runGuiFrontEnd` / `runCliFrontEnd`; a deviation is stated
  in that product's design page with a reason.

### 6.2 P2 A capability checked by a window

- **How it fails**: a plugin builds its view because a `MainWindow` happens to exist, or skips its commands because no
  window exists in a console run, so the headless half is lost.
- **How to detect it**: a console host lists no product commands, or a widget host with no main window creates no view.
- **How to prevent it**: branch on `hasCapability(Widgets)` / `hasCapability(Render)`; keep `MainWindow::current()` only
  as the inner runtime check for a host that declared the capability.

### 6.3 P3 A GUI product that forgets `Render`

- **How it fails**: the host reports `Widgets` only, a command or a plugin that guards its view on `Render` builds
  nothing, and the product looks like it has no renderer although a backend is installed.
- **How to detect it**: `list-plugins` reports the host capabilities; the GUI's host profile is the declaration, not
  a guess from the backend registry.
- **How to prevent it**: set `config.host.capabilities = HostCapability::Render` in the GUI `main` before
  `runGuiFrontEnd`; the leaf adds `Widgets`.

### 6.4 P4 Two front ends overwrite one crash report

- **How it fails**: a front end passes the process name as the crash report name, so the GUI and the console front end
  write the same `<process>_crash.log` and the report of the process that actually crashed is replaced.
- **How to detect it**: the crash file's name does not contain the product id.
- **How to prevent it**: `runGuiFrontEnd` / `runCliFrontEnd` name the report and the log after the product id.

### 6.5 P5 Pre-boot answers grow a data directory

- **How it fails**: `version` or `help` is moved into the host, which reads the configuration and creates
  `<data>/`; a query on a build machine now mutates the user's home.
- **How to detect it**: run `version` with a temporary `HOME` and look for a created data directory (`test_cli` does
  this).
- **How to prevent it**: keep the parse and pre-boot answers in `appfw::runCliFrontEnd()` before hook/logging/`createCliApplication`; `apps::runCliFrontEnd()` only supplies the crash-identity hook.

### 6.6 P6 A template that claims the editing session

- **How it fails**: a new product assumes undo and a dirty-close prompt already exist because the document has
  `isDirty()` and `canClose()`; a user edits, closes, and the result is gone.
- **How to detect it**: `canClose()` returns true for a dirty document and no command sets
  `CommandFlags::Undoable`.
- **How to prevent it**: state the session as `partial` (`F7`), implement it per `M5`, and make the product's design
  page state the same boundary.

## 7. Rejected Options

| # | Option | Why not | ADR |
| --- | --- | --- | --- |
| D1 | A project generator that writes a new product tree | A second shape that must be kept in step with the real one; the directory and this page are the template (`G8`) | none |
| D2 | A `Product` manifest struct beside `AppConfig` | Two answers to "what is this application"; `AppConfig` already carries identity, host, policy, splash and about (`G1`) | none |
| D3 | A framework `Product` base class that owns the boot | The framework owns hosts and lifecycle, not installed products; the app-support unit is the right layer (`G2`, `G8`) | none |
| D4 | Copying `app_shell` into a product | Forks the frame, the document host and the command UI; contributions by id/role already suffice (`G1`, `G5`) | `../decisions/ADR-2026-11-30-a-products-plugins-live-in-its-directory.md` |
| D5 | Business code in the content plugin | A `MODULE` cannot be linked; an algorithm exists only through registration and every suite would reload the plugin (`G2`, `G10`) | `../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md` |
| D6 | A whole-plugin host gate | Loses the headless half of a product; capabilities already express the difference (`G8`, `G5`) | `appfw-app-hosts.md` D11 |
| D7 | Saving window layout and open documents now | No consumer has asked for it; a template's sample must not invent a setting every product would carry (`G8`) | none |
| D8 | A second command surface for a product (its own menu/registry) | A command name is already the identity of every button, page item and CLI token (`G1`, `G4`) | none |

## 8. Tests and Acceptance

| # | Criterion | Test case / command |
| --- | --- | --- |
| T1 | `meshstudio-cli version` prints the display name and version and exits 0 | CTest `meshstudio_cli_version` |
| T2 | `vntest-cli version` prints the display name and version and exits 0 | CTest `vntest_cli_version` |
| T3 | Both consoles list the product commands after the boot consolidation | CTest `meshstudio_cli_list_commands`, `vntest_cli_list_commands` |
| T4 | A console host reports no capability and a GUI-only command as `NotApplicable` | `meshstudio-cli list-commands`, `test_cli` |
| T5 | A GUI host's resolved profile is `Widgets` and `Render` when the product declares `Render` | `GuiApplicationConstructionTest.TheGuiHostReportsWidgetsAndRender` |
| T6 | The product library is one image linked by the plugin, the front ends and the suite | `test_meshstudio`, `meshstudio_product_layout` |
| T7 | The content plugin loads in the console and registers its commands | `test_cli`, `meshstudio_cli_list_commands` |
| T8 | The content plugin builds no view/panel/tab/page in a console host | `meshstudio-cli list-plugins`, GUI suite |
| T9 | The Edit tab is after the View tab and the Open/Export pages withdraw by provider | `MeshStudioRibbonTest.*`, `MeshStudioBackstageTest.*` |
| T10 | The product id is read from the build, never a front-end literal | `check_product_ids` |
| T11 | The document session's implemented half still passes | `test_meshstudio`, `MeshStudioTest.*` |
| T12 | A new product passes the F10 checklist; `vntest` is the second consumer that proves the shared unit is not MeshStudio-shaped | `vntest_product_layout`, `vntest_cli_version`, `vntest_cli_list_commands`, `vntest_cli_product_plugin` |
| T13 | The product's contributions are registrations with product-prefixed ids: the Edit/Select/View tabs `meshstudio.tab.mesh` / `meshstudio.tab.select` / `meshstudio.tab.view`, the provider `meshstudio`, the dock ids `meshstudio.dock.*` | `MeshStudioRibbonTest.*`, `MeshStudioBackstageTest.*`, the panel ids in `MeshStudioPlugin.cpp` |
| T14 | A product catalogue is one table: every row builds the model value it states, ids and kinds are unique, an unbuildable variant is absent, and the su, with the framework mark as the fallback for an identity that declares none | `ProductIdentityTest.ProductMarkAndSplashTextComeFromTheIdentity`, `ProductIdentityTest.UndeclaredMarkLeavesTheFrameworkFallbackToTheReader`, `AppMarkTest.WindowIconAndSplashLogoUseTheApplicationMarkAndItsThemeVariant`, `AppMarkTest.FrameworkDefaultMarkServesAnIdentityWithNoMark`, `GuiTest.AboutPanel_FollowsTheThemeWithTheDarkLogoVariant` |
| T16 | Every application mark is a transparent flat glyph on the compact 256 canvas, any dark colourway changes only fill/stroke colours and draws the same glyph, matches its `app.qrc` aliases / `app.rc` icon and the ICO's standard size set with each entry's ink filling at least 97 % of its canvas | CTest `check_icons` (`scripts/check_icons.py`); `tools/vnicon` regenerates the auto-fitted `.ico` from the SVG |
| T15 | Product identity carries the application mark and splash text once; the framework installs the mark as window icon and theme-aware splash/about logo | `ProductIdentityTest.ProductMarkAndSplashTextComeFromTheIdentity`, `AppMarkTest.WindowIconAndSplashLogoUseTheApplicationMarkAndItsThemeVariant`, `GuiTest.AboutPanel_FollowsTheThemeWithTheDarkLogoVariant` |

## 9. Status and Evolution

### 9.1 Current Status

The declaration (F1), the two front ends (F2/F3), the product library (F4), the content plugin (F5), the shell
contributions (F6), the test seams (F8), the capability guards (F9), the conformance checklist (F10) and the extension
points (F11) are in place. The standard boot lives in `src/apps/common` and both products' four front ends are
declarations over it. The build namespace split (2.10) is enforced by `vn_add_plugin()` and the reserved-prefix check,
so a plugin target and an executable file can no longer share a name. MeshStudio is the reference product and `vntest`
is the second consumer that keeps the shared unit honest.

### 9.2 Known Gaps and Backlog

- The editing session's undo and a refusing `canClose()` (`M5`) are in `../backlog/meshstudio.md`; until they
  land, `F7` is `partial` and `N5` of `meshstudio.md` still holds.
- Window layout / open-document persistence has no consumer; it stays out of the template (`D7`).
- A scaffold generator stays rejected (`D1`) until a product is created by someone who cannot read `meshstudio.md`;
  at that point the trigger is a second template consumer, not this page.

### 9.3 Compatibility and Migrationleaves
  `AppInfo::logo` / `logo_dark` empty and the framework's built-in mark applies at read time (it no longer maps to the
  shell's `:/icons/about.svg`). `productConfig()` maps a declared mark to `AppInfo::logo` / `logo_dark` and fills
  `SplashConfig::title` / `subtitle` from the identity's display name and description. A front end that set either
  explicitly may remove its copy (the value is the same). A GUI product's content plugin that still carries a
  hand-written inline SVG icon replaces it with the `vn_product_mark_header()` header (`2.2`s a declared mark to `AppInfo::logo` / `logo_dark` and fills
  `SplashConfig::title` / `subtitle` from the identity's display name and description. A front end that set either
  explicitly may remove its copy (the value is the same).
- `vn_add_plugin()` returns `vn_plugin_<short_name>` and the module file keeps `<short_name>`. A consumer that named the
  short name as a target (`add_dependencies(..., meshstudio)`, `$<TARGET_FILE:meshstudio>`) moves in the same batch; the
  helper refuses a product id or NAME that starts with the reserved `vn_plugin_` prefix.
- `runGuiFrontEnd` / `runCliFrontEnd` are new; `main.cpp` becomes a declaration. A product with a bespoke boot keeps
  its own `main`.
- The GUI front end now declares `Render`; a host profile that previously reported `Widgets` only for a GUI product
  will report both, which is the documented profile in `appfw-app-hosts.md` §2.3.

## 10. References

### 10.1 Code

- `src/apps/common/vine/apps/ProductIdentity.hpp`, `src/apps/common/src/ProductIdentity.cpp`: the shared identity,
  build facts and about defaults.
- `src/apps/common/vine/apps/ProductRun.hpp`, `src/apps/common/src/ProductRun.cpp`: the standard GUI and console boot.
- `src/apps/common/vine/apps/CloseQuestion.hpp`, `src/apps/common/src/CloseQuestion.cpp`: the shared dirty-close/quit
  policy over product-owned wording (`ProductSession`).
- `src/apps/meshstudio/gui/main.cpp`, `src/apps/meshstudio/cli/main.cpp`: the reference declarations.
- `src/apps/meshstudio/kit/`, `src/apps/meshstudio/plugins/meshstudio/`: the reference library and content plugin.
- `src/apps/vntest/`: the second consumer of the shared unit.
- `cmake/VineProductHelper.cmake`, `cmake/VinePluginHelper.cmake`: the product and plugin build contract.
- `tests/test_meshstudio/`, `tests/test_gui/`, `tests/test_cli/`: the three test seams.

### 10.2 Documents and ADRs

- `appfw-app-hosts.md` §2.1, §2.3, §2.4, §2.16: the framework's host contract, capabilities and the product tree.
- `appfw-document-model.md`: document identity, lifetime, the open set and the view layer.
- `appfw-plugin-system.md`: discovery, loading, unload order and domains.
- `appfw-backstage.md` §2.9 / F13, `appfw-ribbon.md`: contribution by id/role and provider withdrawal.
- `meshstudio.md`: the reference product's own design.
- `app-vntest-cli.md`: the console front end's contract.
- `../decisions/ADR-2026-11-30-a-products-plugins-live-in-its-directory.md`.
- `../decisions/ADR-2026-12-01-meshstudio-business-is-a-product-library.md`.
- `../decisions/ADR-2026-12-01-meshstudio-workbench-and-editing-direction.md`.

### 10.3 External Sources

- Qt's `QCoreApplication` / `QApplication` split, for "which capability a host leaf structurally guarantees".
- Visual Studio Code's extension host and Blender's `background` mode, as examples of a product declaration plus a host
  profile rather than a per-product copy of the boot.
