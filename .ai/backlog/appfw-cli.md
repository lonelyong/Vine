# appfw CLI backlog

> Open items only; without a trigger condition it is not done. Closed items are deleted.

## 1. Actionable Now (No Trigger)

Empty.

## 2. Trigger-gated

| # | Item | What | Trigger | Source |
| --- | --- | --- | --- | --- |
| T1 | Command-level JSON | A serialisation contract for `CommandResult` data so `--json <command>` can answer one document. `CommandResult::data()` is `std::any` today; the envelope alone is not a payload contract. | A consumer needs machine-readable command output rather than human text. | `../design/app-vntest-cli.md` §5.1, §6.10 |
| T2 | Declarative command parameters and help | Per-command parameter metadata (name, type, default, required) so `help <command>` can print a signature and a completion source can be generated. | `help <command>` must show parameters, or a shell completion needs them. | `../design/appfw-command-arguments.md` §9 |
| T3 | External subcommand executables | Resolve `vntest-cli-<name>` from `PATH` when `<name>` is not a registered command, and pass the remaining tokens to it. | A command must ship outside the plugin tree or in another language. | `../design/app-vntest-cli.md` §1.3 |
| T4 | Per-host plugin deployment | A host subdirectory or a sidecar manifest that lets discovery read metadata without `dlopen`ing a library whose static initializer assumes another host. | A plugin's static initializer cannot be made host-neutral, or discovery cost becomes measurable. | `../design/appfw-app-hosts.md` §6.1, §9.2 |
| T5 | `AppfwCore` / `AppfwGui` split | Separate the headless managers and command layer from the Qt widgets layer so the CLI does not link `vn::Graphics` and `vn::Window`. | CLI package size or startup time exceeds the measured budget, or a headless-only platform cannot ship the full library. | `../design/appfw-app-hosts.md` §9.2 |
| T6 | Minimum framework version in `PluginInfo` | A semver field beside the ABI revision, checked before loading, so a plugin can require behaviour newer than its ABI. | A plugin needs a framework behaviour that the ABI handshake cannot express. | `../design/appfw-app-hosts.md` §1.3 |
| T7 | Config file lock | Serialise concurrent writers (GUI and a `--save-config` CLI) or merge atomically; ReadOnly is the current mitigation. | A lost update is observed when two front ends write the shared configuration. | `../design/appfw-app-hosts.md` §6.8 |
| T8 | CLI output controls | `--no-color`, `--log-file <path>` and `--timeout <duration>`; the first two are presentation, the third bounds a batch command. | A consumer asks for a log file or a batch timeout, or a terminal's colour escapes pollute a log. | `../design/app-vntest-cli.md` §5.1 |
| T9 | Shell completion | Generate completion scripts from command names and (after T2) parameter metadata. | A package ships shell completion for `vntest-cli`. | `../design/app-vntest-cli.md` §1.3 |
| T10 | Hard load-time host requirement | A plugin whose `load()` cannot be made host-neutral needs a declared load gate (or a per-host deployment). | A plugin's `load()` genuinely cannot run without `Widgets` / `Render`, and guarding inside `load()` is not possible. | `../design/appfw-app-hosts.md` §2.4, §6.1 |
| T11 | Dynamic availability provider | Let a binding ask a command's dynamic `availability()` for grey-out, not only its declared requirements. | A command's dynamic condition must be visible before the click, not only as a `NotApplicable` result. | `../design/appfw-app-hosts.md` §6.12, §9.2 |
| T12 | Declared capability id set | An open id set (`view_capabilities` / document capabilities, strings kept as constants in the owning SDK header, like `document_types`) that lets the binding and `--list-commands` grey out an ability before dispatch. Abilities themselves are interfaces the target derives; this item only mirrors the ones that must be listed. The shell's five `set_shading_*` buttons are the nearest candidate: they stay enabled on a view without a 3D area and refuse on click. | A command must be greyed out before dispatch on an ability it can only check at dispatch, and a dynamic provider (T11) is not enough because it needs an instance. | `../design/appfw-app-hosts.md` §2.7, §6.11 |
| T13 | Document categories | A category on `DocumentTypeRegistration` (for example model / mesh / drawing) so a command can target a family without listing every type id. | A command must apply to a family and listing every id is unmaintainable. | `../design/appfw-app-hosts.md` §1.3, §2.7 |
| T14 | Plugin install domain choice | A user-facing install action chooses Shared (all products) or Product (this app); the listing shows domain/scope/product. | A plugin is installed from the manager dialog or CLI and the user must choose its visibility. | `../design/appfw-app-hosts.md` §2.14, §3.1.10 |
| T15 | Per-product plugin preference | A disable/enable preference scoped to one product while the plugin remains shared. | A user needs a shared plugin in one product but not the other. | `../design/appfw-app-hosts.md` §6.19 |
| T16 | `--open` has no automated test | The GUI product's `--open <type-id>` path (`AppShellPlugin::postLoad()` - argv parse, `DocumentManager::create`, the window gate) is exercised only by hand. A fixture document type without a view can open without a render session, so the path can be pinned headlessly. | The startup beats or the argv handling change again, or a second command-line option is added. | `../design/appfw-app-hosts.md` §3.1.9 |
