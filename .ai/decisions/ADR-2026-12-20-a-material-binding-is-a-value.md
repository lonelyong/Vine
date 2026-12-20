# ADR-2026-12-20: a material binding is a value, and material data has one vocabulary

- Status: accepted
- Date: 2026-12-20
- Related: `../design/graphics-material.md` §2.2 / §2.14 / §4.1, `../design/graphics-architecture.md` 2.24,
  `src/viz/graphics/sdk/vine/graphics/{MaterialParameters,MaterialDescription,MaterialBinding,Material,MaterialInstance}.hpp`

## Background

The material model had grown three overlapping spellings of the same facts: `MaterialValues` was a
polymorphic `Object` base acting as the "read face" of both `Material` and `MaterialInstance`; it also held
the 13 forwarding getters that restated `MaterialParameters`; `MaterialItem` was a hand-written 15-bit
override vocabulary; and every holder (`DrawItem`, `Geometry`, `Primitive`, `StateNode`) stored an
`sptr<MaterialValues>`. The type names did not say what each thing was (`MaterialValues` versus
`MaterialParameters`), and `MaterialValues` derived `vn::Object` even though no code calls `obj_cast` on a
material and materials have no `Object*` release channel (their block is packed per draw).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `MaterialValues` as the common read-face base and rename it | One pointer per holder; smallest change | Keeps a polymorphic base and its awkward role between asset and value; `Material` / `MaterialInstance` still inherit `Object` and a vtable; the read-face name cannot say "asset or instance" without inventing another base name (`G1` / `G4`) |
| B. One `Material` class with an optional parent | Fewer names; asset/instance become one type | Override semantics become runtime data; `parent` can point at an instance unless release-time checks replace the compile-time one; rejected by `graphics-material.md` D2 (`G1` / `G4`) |
| C. Filament-style: only `MaterialInstance` is attachable; `Material` is an asset only | Two content types and no binding/read-face type | Needs a default-instance ownership answer under `sptr`: a `Material` owning a shared default instance cycles, per-holder wrappers allocate for every `setMaterial(asset)`, and a shared mutable default instance changes every user. Direct asset attach is cheap today, so this trades ownership complexity for one name |
| D. Split into `MaterialParameters` (payload) + `MaterialDescription` (published value) + `Material` (asset) + `MaterialInstance` (overlay) + `MaterialBinding` (value naming either) | Each concept has one home and one word; no polymorphic/Object base; holders store a plain value; `Material` / `MaterialInstance` remain concrete content nodes | Breaking SDK/ABI shape; every holder field and backend contract moves to `MaterialBinding`; release needs typed overloads |
| E. Runtime parameter bag (`std::variant` / string keys) or macro-generated public fields | Generic reflection for future UI/file IO | Runtime lookup replaces compile-time field checks (`G4` / `G10`), and macro-generated declarations are invisible to the doc and ABI-freeze tooling that parses the public headers (`G11`); no consumer needs runtime reflection today (`G8`) |

## Decision

Option D. The public material vocabulary is:

- `MaterialParameters`: the one value struct (factors, `alpha_mode` / `alpha_cutoff`, optional `double_sided`,
  and the five-slot `textures` array); defaults are the engine's default material.
- `MaterialDescription`: immutable `ContentRef` + `MaterialParameters` at one revision, built once per
  revision behind `detail::DescriptionCache` (the same shape as `GeometryDescription` / `ShaderProgramDescription`).
- `Material`: the shared asset content node; owns its id, name, parameters, revision and description cache.
- `MaterialInstance`: the sparse overlay over one `Material` (single hop, parent is typed `Material`), holding
  an override `MaterialParameters`, a `MaterialParameterMask`, and its own id/name/description cache.
- `MaterialBinding`: the value a drawable carries; it holds a `Material` or `MaterialInstance` handle (or is
  empty for the engine default) and forwards `resolved()` / `revision()` / `description()` / `cachedDescription()` /
  `name()` / `id()` / `asset()` / `instance()`.
- `MaterialParameterId` (stable bit values, one per scalar and per texture slot) and `MaterialParameterMask`
  replace `MaterialItem` and the free bit helpers; `applyMaterialOverrides` copies exactly the stated items.
- Materials no longer derive `vn::Object`; `RenderDevice::releaseContent` / `RenderEngine::releaseContent`
  gain typed `const Material&` and `const MaterialInstance&` overloads (the Vulkan device answers `initialized()`).

The implementation keeps the public declarations explicit (not macro-generated) so the doc, header-symbol and
backend-ABI gates see every field/enumerator; `MaterialParameters`, `MaterialParameterId`,
`MaterialParameterMask` and `applyMaterialOverrides` remain the single parameter vocabulary. `MaterialValues`,
`MaterialItem`, the forwarding getters and `MaterialDescription::isTransparent` are removed (the one
transparency rule is `alphaModeSortsTransparent`).

## Consequences

- Good: five names, each with one job (payload, snapshot, asset, instance, binding); `Material` /
  `MaterialInstance` lose `Object` and the metatype; holders store a value with no vtable; the material family
  is out of the `Object*` release cast and uses explicit overloads; no field list is repeated as a family of
  getters.
- Bad / cost: `VN_RENDER_BACKEND_ABI_VERSION` moves 36u -> 37u; holders' material fields change type and
  `DrawItem::material` / `Geometry` / `Primitive` / `StateNode` APIs are breaking; tests and app code that
  called the old getters or compared `sptr<MaterialValues>` are updated in the same batch (no aliases kept,
  per `ADR-2026-11-18-public-vocabulary-unification.md`).
- Rejected again later if: an external consumer needs a common pointer type across both asset and instance
  (a binding is a value, not a pointer), or if a second live material kind (not an overlay) appears; that
  would be a new content type behind the same `MaterialBinding` value, not a return to a polymorphic base.

## Evidence

- `tests/test_graphics/MaterialInstanceTest.cpp` covers override/clear/resolve/revision/transparency/parent-swap
  through `resolved()` and `MaterialParameterMask`; `MaterialTest.*` covers defaults/setters/textures/revision;
  `ObjectFamilyTest.cpp` pins `Material` / `MaterialInstance` as non-`Object`; `ResidencyTest.cpp` covers the
  typed `releaseContent` overload; `test_graphics`, `test_vk`, `test_gui`, `test_robotstudio` and
  `test_meshstudio` pass.
- `python3 scripts/check_backend_abi.py`: 0 findings at 37u; baseline line appended; `check_header_symbols`,
  `check_public_docs`, `check_include_hygiene` and `check_api_style` are clean.
