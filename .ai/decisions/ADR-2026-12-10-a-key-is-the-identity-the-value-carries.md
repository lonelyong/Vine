# ADR-2026-12-10: a key is the identity the value carries, and a lease says whether it ended

- Status: accepted
- Date: 2026-12-10
- Completes: `ADR-2026-12-10-liveness-is-a-lease-the-value-states.md` - that ADR took the LIFETIME duty away from a
  cache entry's share. This one takes the remaining duty away from its KEY: "which value is this" is now the value's own
  `ContentRef`, and no lookup compares a row against the value it found.
- Related: `../design/vk-backend.md` 2.5 / 2.18 / 2.25, `../design/graphics-architecture.md` 2.21 (the four identity
  shapes), `../design/graphics-sessions.md` 2.4 / 3.1.5, `../design/graphics-threading.md` 2.22 / `C27`,
  `../design/graphics-content-lifecycle.md` 2.10, `ADR-2026-11-11-content-identity-is-a-handle.md`,
  `src/viz/graphics/sdk/vine/graphics/ContentId.hpp`

## Background

`gfx_backend_vk`'s residency tables outlive a frame and have to answer "is what I built for this value still the thing
the frame is drawing". The content half of the module answers "which value is this" with `ContentRef{id, revision}`
(plan rows, fact tables, snapshots - `graphics-architecture.md` 2.21), and `ADR-2026-11-11` made the handle the identity
of every content kind. Three residency tables still answered it with an **address**:

| Table | Key | The value's own identity |
|---|---|---|
| the geometry table and `FrameBuilds::resolved_` | `const GeometryDescription*` | the `NodeId` `Geometry` inherits from `Node`, plus `revision()` |
| the program table | `{const ShaderProgramDescription*, variant}` | `ProgramId` on the description, plus `revision()` |
| the image table | `const Texture*` + a revision field | nothing - `TextureTag` existed and nothing minted it |
| `ResidencyClaims` | `const void*` (the description's address) | the same ref the tables store |

Two keys for one identity is already a defect on its own (the program table answered "which program revision" by
address while the pipeline table beside it answered by `ContentRef`). The address key had a second cost: while the key
was also the identity, a NEW value at a recycled address made two identities share one key, so **every lookup had to
re-establish which one it had**:

- `ensureGeometry` withdrew a row whose address now belonged to a different description;
- `ensureProgram` did the same, plus a `source.get() == description` test on the hit path;
- `viewFor` compared the entry's leased texture against the caller's and its revision against the caller's.

Three spellings of one guard, and the guard existed only because the key was an address. `vk-backend.md` `C8` had to
state it as a rule ("a row is served only while it names the live shape its key is the address of") - which is an
honest statement of a defect, not a design.

The identity was not missing. `Geometry` is a `Node`, so it is constructed with a generation-checked `NodeId`;
`ShaderProgram` mints a `ProgramId` and its description already carries it; only `Texture` minted nothing. Two smaller
defects sat in the same neighbourhood and are closed by the same batch: `~RenderEngine` announced its end AFTER
`teardown()` under a comment that claimed the opposite (the framework's oldest lease owner did not follow its own rule),
and `TargetTable::Lease` was a second type called `Lease` in the module with the OPPOSITE meaning (a frame's mutual-
exclusion claim, not a liveness handle).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep the address key and the guard, and document it | No work | The guard is the only place that knows the key is not an identity; `C8` has to stay written as an exception, and the next table inherits the class (`G11`, `G1`) |
| B. Key by the `LeaseCell`'s address (`D2`) | No registry work | A cell dies with its value, so the address is recycled - the defect being fixed, spelled with the newer object (`G1`) |
| C. Key by `ContentRegistry::alive()` (`D3`) | One authority | The query takes the process-global lock and is documented "once per content object lifetime, never per frame", while a sweep runs per entry per frame (`G10`) |
| D. Invent a `GeometryId` for `Geometry` (`D1`) | One spelling per kind | `Geometry` inherits its identity; a second id for one object is two answers to one question, and `.ai/memory/graphics.md` already settled it. It would also mean two registry slots per geometry (`G1`, `G14`) |
| E. Give `Buffer` a content id so all tables key alike (`D9`) | Symmetry | `Buffer` lives in `base/core`, names no content-domain identity, and its `(address, revision)` key is legitimate because the lease keeps the address honest; the cost is every `Buffer` in every module for one table's symmetry (`G14`, `G8`) |
| F. Key by the value's own `ContentRef`, minting the one id that is missing | One answer per kind; the guard class is DELETED rather than documented | One registry insert/erase per `Texture` lifetime; a hash over 12 bytes instead of a pointer compare; a layout change on two SDK value types (an ABI revision) |

Chosen: **F**.

## Decision

- **A content row is keyed by `ContentRef`**: the geometry table and `FrameBuilds::resolved_` by
  `GeometryDescription::ref()`, the program table by `{ShaderProgramDescription::ref(), variant bits}`, the image table by
  `Texture::ref()`, and `ResidencyClaims::Key` is `ContentRef` itself. The upload table keeps `StreamKey{address,
  revision}`, because a `Buffer` names no identity and its lease is what keeps the address honest.
- **The values carry what they are**: `GeometryDescription` stores its `ContentRef` (the geometry's `NodeId` and the
  revision it was read at - `revision()` now reads the ref, so the two cannot disagree) and `ShaderProgramDescription` /
  `Texture` answer `ref()`; `Texture` mints a `TextureId` on the constructor's LAST line (after every refusal, so a
  throwing construction leaks no slot) and releases it right after its destructor's first-statement announcement.
- **The identity guard is deleted, not documented**: no lookup compares a value against the row it found, and `C8`
  becomes "the key is the identity". What a lookup still validates is the BYTES (`bindingsCurrent` compares a channel's
  `Buffer` revision against the upload it reads) - that is the reader's view, not the entry's key.
- **A row found under a live identity re-leases that identity**: a host can set a geometry's revision back to an older
  number, producing a second description object for one identity; the row is the same value's row, so its lease is
  re-stated for the live object instead of being swept out from under it.
- **`ResidencyClaims` converts in the same batch** (not one batch later): its key was the same description the geometry
  table stores, so leaving it on `const void*` would have kept two spellings of one identity for one release.
- **The announcement's placement is a rule with a gate**: `announceAlive(...)` on a constructor's last line and
  `announceDead()` as the destructor body's first statement, enforced for every `LeaseCell` owner under `src/` by
  `scripts/check_lease_announcement.py` (ctest `check_lease_announcement`). `~RenderEngine` moves its announcement to the
  top; the rule is cited from `graphics-threading.md` 2.22 / `C27` and `graphics-content-lifecycle.md` 2.10.
- **One name per concept**: `TargetTable::Lease` becomes `TargetTable::Claims` (`lease(driver)` -> `claim(driver)`). `Lease`
  means liveness in this tree, and the claim set is mutual exclusion - the opposite promise. `vn::Lease` itself does not
  move: it is SDK vocabulary with six in-tree holders.

### The four questions the design left open, and their answers

- **Does `ShaderProgramDescription::ref()` exist, or does the backend call `contentRefOf(id(), revision())`?** It
  exists. Three kinds answer one spelling (`G6`), the helper is a non-virtual out-of-line reader, and the ABI surface
  counts data members and virtuals - a method costs no layout, so Q1 has no downside to weigh.
- **Does `Texture` mint a `TextureId`?** Yes. It is the last of its class: after this, no residency lookup carries an
  identity comparison, and that deletion is the test of the design. The cost is one registry insert/erase per texture
  lifetime - not per frame - against a service the registry documents for exactly that cadence (`G10`).
- **Is the announcement gate its own ctest, or a rule inside `check_comment_blocks.py`?** Its own script. It follows
  `check_vk_limits.py` / `check_vk_layout_literals.py` (one rule, one gate, one name in `ctest` output), and folding a
  lifetime rule into the comment-block gate would hide it behind a check about documentation structure.
- **Does `ResidencyClaims` convert in the same batch?** Yes - see the decision above. A second spelling of one identity
  for one release is exactly what `G1` charges for.

## Consequences

- **A recycled address is a different identity by construction**: the registry moves a slot's generation on release and
  retires a slot whose generation would wrap, so no row built for a destroyed value can be found by the new one, whatever
  the allocator does. The guards that used to notice are gone and nothing replaces them.
- **The identity now travels with the value**, so a release verb reads it off the LIVE description the host named
  (`cachedDescription()` + `peek` stay, `D8`): computing a ref from the object's current revision would silently skip a
  resident superseded row.
- **`VN_RENDER_BACKEND_ABI_VERSION` moves to `11u`**: `GeometryDescription` and `Texture` each gained a data member, so a
  module built against `10u` reads the members that follow at their old offsets. Baseline line appended.
- **Costs**: a `ContentRef` key is a hash over two words plus the id bits instead of a pointer compare, and a texture pays
  one registry insert/erase per lifetime. Neither is on a per-frame path that had a count: the tables are keyed once per
  resolved content per frame, which is the operation the pipeline table already did with a `ContentRef` key.
- **`TargetTable` keeps its own key** (the host `RenderTarget*`): a target is named by the host's object and has no
  content-domain id; only its claim set is renamed.

## Evidence

- `VkResidencyTest.TwoDevicesEndTheirOwnEntryForOneSharedValue` - two devices, one geometry, one program: both rows end
  with `live == 0`, which a `Lease` makes answerable and which an identity key cannot disturb.
- The recycled-address cases (`VkResidencyTest.ARecycledTextureAddressDoesNotServeThePreviousPixels`,
  `VkBuiltinProgramTest.ARecycledAddressDoesNotInheritThePreviousInstanceBytes`) still pass with the guards deleted: the
  mutation that once reddened them (serve the predecessor's row) no longer compiles, because the key is not an address.
- `VkResidencyTest.TheSecondFrameOfTheSameContentBuildsNothing` and the per-table steady-state cases: a converted table
  uploads and compiles nothing on a warm frame.
- `python3 scripts/check_lease_announcement.py` reddens when `announceDead()` is moved below a statement (measured on
  `~Texture`); `LeaseTest.GoneIsStatedBeforeTheOwnersMembersAreDestroyed` stays the behavioural witness.
- `tests/test_vk` 305 cases (304 passed, 1 allocator-dependent skip), `test_graphics` 795, `test_core` 178, and
  `scripts/check_backend_abi.py` green at `11u`.

## Reopening

- If a host ever needs a table keyed by a value that mints no identity AND whose address cannot be kept honest by a lease,
  the answer is a minted id at that value's home - not an address key with a guard around it.
- If the `Texture` id's registry traffic ever appears in a profile (one insert/erase per lifetime today), the measurement
  is the trigger for revisiting the minting, not a return to the address key.

## Addition (2026-12-10)

- **A row must also prove the SHAPE, and only the geometry table can.** The ref says which value, so a hit needs no identity
  comparison - unless the host reports an OLD revision again (`Geometry::setRevision`, the hazard the SDK warns about and
  cannot detect), which describes one identity with another shape. `bindingsCurrent` therefore asks the shape too (channel
  slots, primitive slots) and `republish` shapes its replacement from the description rather than from the row it replaces, so
  that frame draws what the ref names (`VkResidencyTest.AReferenceReportedAgainWithAnotherShapeDrawsTheShapeItNames`). The
  program table takes the ref at its word: a program's shape is its TEXT, and comparing text on every lookup is per-frame work
  spent on a host mistake (`G10`). The two tables answer differently because the facts they hold differ, not because one of
  them is lax.

## Correction (2026-12-10, later the same day)

- **The Addition above is WITHDRAWN.** It had the geometry table prove the SHAPE of the value a ref names, and argued the
  program table's silence as a cost difference. That repair cannot be completed: the VALUE half - a program's text, a
  buffer's contents - is compared nowhere, so a byte rewrite under a rolled-back revision keeps drawing the first value
  whatever the geometry table does. A repair that covers one half makes one contract answered two ways across five tables
  (`G1`), and it pays one live read per binding per frame for it (`G10`). `bindingsCurrent` is back to the upload's key,
  plus the BOUNDS answer it must make itself (a description with more channel slots than the row is re-resolved, never read
  past the end). The witness this Addition names was deleted with the check; git keeps it.
- **The finding is real, and its home is the SDK.** A reported revision that goes backwards is `Geometry::setRevision`'s
  documented hazard, and only the SDK can make it impossible (a report that always moves the value forward, so one ref can
  never name two values). That is backlog `T106`, trigger-gated on the next batch that may change what `setRevision`
  answers - not on a table that would have to guess.
- **One contract, five tables**: stream, geometry, program, texture and claim tables all find a row by the identity the
  value carries and re-check only that identity. `vk-backend.md` 2.5 states it, and `D16` records why the alternative was
  rejected.
