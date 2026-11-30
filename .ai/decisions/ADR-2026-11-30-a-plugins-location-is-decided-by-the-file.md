# ADR-2026-11-30: a plugin's location is decided by the file, not by whoever indexes it

- Status: accepted
- Date: 2026-11-30
- Related: `../design/appfw-plugin-system.md` (§2.1, F9, N16, D15), `../design/appfw-app-hosts.md` (§2.14, C13)

## Background

Every policy question about a plugin - may the user disable it, does an administrator's registration apply, what is its
`PluginScope` and `PluginDomain` - needs one answer to "where did this library come from". Three code paths answered it,
each from what it happened to hold:

1. `collectCandidates()`, the scan, knew the root it walked: a library listed by `builtInPluginDirectory()` was `BuiltIn`.
2. `load(name_or_path)` went through `locationOfPath()`, which asked the registrations **first**: a registration that
   named the same file made it `User`, subject to `enabled = false` and to the user's preference.
3. `isPluginEnabled(name, library)` answered "ships with the application" from the **discovery entry's** scope, not from
   the `library` the caller passed - so a caller asking about a specific file got the answer for whichever copy the last
   scan happened to record.

The consequence is a file whose treatment depends on the path taken to it: with a registration indexing a file inside
the application's own plugin root, `load(path)` reports `DisabledByPolicy` and returns `nullptr` while `loadAll()` loads
the same file, because the scan classifies it `BuiltIn` and `BuiltIn` is decided before the registration policy. Adding a
registration would *weaken* a shipped plugin's protection, which is the opposite of what an administrator writing it means.

## Options

| # | Option | Benefit | Cost |
| --- | --- | --- | --- |
| A | The registration wins (pre-ADR `load()` behaviour) | An administrator's file is obeyed wherever it points | Contradicts the documented decision order (BuiltIn before registration policy); one file is treated two ways depending on the call; a registration silently removes a shipped plugin's protection |
| B | The file decides: the application's own roots first, a registration second (chosen) | One answer for a scan, an explicit `load()` and a host's question; matches the order a scan already applied | A registration pointing into the own roots no longer disables what it names - it indexes a shipped plugin, which is not the user's to disable by definition |
| C | Keep answering per caller (status quo) | No change | The divergence itself is the defect: two answers to one question (`G1`), and the wrong one wins on one path |
| D | Refuse a registration whose `path` lands in the application's own roots | The conflict cannot be expressed | A second rule for a case where a no-op is the correct answer; an installer that registers the shipped file (to pin it, or to migrate an old install) would get an error it cannot act on |

## Decision

Adopt B.

- `PolicySnapshot::locationOf()` is the only implementation. It asks `isBuiltInPath()` first - this product's root is a
  `Product`-domain location, the shared root a `Shared` one - and only then looks for a registration that names the
  library or the directory holding it. Anything else was named by a caller and is reported as a shared per-user plugin.
- `refusal()` no longer takes a `built_in` flag. Each of the three callers used to compute that flag from its own view,
  which is how the views could disagree; the rule now reads it from `locationOf()`. `allows()` follows.
- `isPluginEnabled(name, library)` asks about the library it was handed (falling back to the discovered path when only a
  name is known), so its answer is the one `load()` takes for that file.
- The scan (`collectCandidates()`) reports `PluginEntry::scope` / `domain` / `product_id` from the same function, so the
  listing and the decision cannot disagree either.
- The snapshot canonicalizes each registration `path` once, where it is taken, instead of once per plugin per
  registration: a list question (`pluginEntries()`, rebuilt on every filter keystroke in the manager dialog) used to walk
  the filesystem `entries x registrations` times.

## Consequences

- Good: a registration that indexes a shipped plugin is a no-op for policy, and the log/`detail` still tells the reader
  that the registration exists and is disabled for all users.
- Good: `load()`, `loadAll()`/`rescan()` and `isPluginEnabled()` cannot classify one file differently; the answer is a
  property of the path, which is what "BuiltIn" always meant.
- Good: one canonicalization per registration per snapshot instead of one per plugin per registration.
- Bad / cost: `locationOf()` canonicalizes the library path for each question, so a policy question now costs a
  `weakly_canonical` (a few `stat`s) more than the flag a caller used to pass in. It is per plugin, not per plugin per
  registration, and the list path is still dominated by reading the modules (see N16).
- Bad / cost: a path that is inside the application's roots but that discovery never lists (a private dependency
  directory, say) is `BuiltIn` for policy purposes; such a registration cannot disable it. That is consistent with the
  file's location, and the case is a packaging mistake rather than a policy one.
- Trigger (when to reopen): a real need for an administrator to disable a file the application itself ships - that is a
  packaging question (stop shipping it, or a per-host directory), not a registration-file question.

## Evidence

- `PluginManager.cpp` `locationOfPath()` (before this ADR): the registration loop ran before `isBuiltInPath()`; `load()`
  turned its `scope` into the `built_in` flag, while `collectCandidates()` passed the root it had walked.
- `PluginLifecycleTest.ABuiltInCopyCannotBeDisabledByARegistration` pins the agreement: a registration naming a library
  inside the built-in root reports `enabled = false` and `load()` still returns the instance.
- `PluginLifecycleTest.PathKeyedRegistrationBlocksAnExplicitLoad` stays green: a registration keyed by a location outside
  the own roots still blocks an explicit `load()`.
