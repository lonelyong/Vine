# ADR-2026-12-08: A geometry is a shape and a placement

- Status: accepted
- Date: 2026-12-08
- Related: `../design/robotstudio.md` (2.33, 2.34, 2.36, F24, F25, C32, C33, R25, R26, T41, T43, P15, P16),
  `../design/appfw-command-arguments.md` (2.3, 2.7), `../backlog/robotstudio.md` (RS1, RS18, RS19)

## Background

A rigid body carries two lists, `visuals()` and `collisions()`, and both `Link` and `RigidObject` expose them through
`IRigidBody`. The model stores the same pair in both lists - an `intrusive_ptr<Shape>` and an `Isometry3d` - and a visual
adds a material. The product package round-trips primitives and triangle meshes for both lists, and the panel already
labels a stored mesh, a BREP and a point cloud by their `ShapeType`.

The builder, however, only created a collision body from a three-primitive `CollisionShape`, through one
`CollisionSpec` that mixed three facts: which kind to make, the dimensions that kind reads, and the placement. A visual
had no creation path at all, so the panel's Visual page could only assign a material to an imported visual.

The reference builder (`/home/sa/vmr`) unifies the two slots over its own shape family: one `ShapePage` enum, one set of
add/remove/parameter/path functions, and one `ShapeTypeInfo` table keyed by the shape class. Four questions decided this
ADR:

1. Is the shared concept "a primitive", "a collision", or "a geometry"?
2. How is a kind identified - a second enumeration, or the model's own type descriptor?
3. Where does a file path live?
4. How are the two slots expressed in the command API?

A framework fact constrained the fourth: a typed call (`CommandArguments::fromValues`, the panel's entry) carries no set
token, so dispatch selects the default set; a command with a `primitive` and a `mesh` set could not be reached from the
panel in its non-default set (`CommandManager.cpp`'s set resolution).

## Options

| Option | Benefit | Cost |
|---|---|---|
| A Keep `CollisionSpec` and add a sibling `VisualSpec` when visual creation lands | No change now | Two vocabularies, two builders and two forms for one shape; a kind added once is spelled twice; the visual and collision slots can drift |
| B **A geometry is a `Shape` + a placement, with one table keyed by the model's `vn::Type`** | One concept, one builder, one form; adding a kind is one row + one factory; the model stays the identity of a kind | A kit ABI change; the table is a new public surface |
| C One `addGeometry(IRigidBody&, GeometryRole, spec)` with a runtime role enum | One function name for both slots | `IRigidBody` already names the two lists; the role is the verb, and a runtime enum moves the choice into a switch inside the rule (`G8`) |
| D `std::variant` in the public source value | The type system names the alternatives | ABI layout and access noise across the product package; the kit's public values are hand-shaped for that reason |
| E Store the file path on `Visual` / `Collision` | A mesh geometry can show and edit its file later | A second truth beside the package's IO; a rewrite generates a new file name, so the stored one drifts (`G1`, `G14`) |
| F Two parameter sets, `primitive` and `mesh` | Each spelling states exactly its own required fields | A typed call cannot select a non-default set, so the panel could not reach the mesh set; the fallback would be a UI that builds canonical lines (a second grammar) |
| G Offer BREP and point cloud now | One vocabulary for every model shape | The workcell IO has no tag for either, and no loader the kit can call creates one; an enum value with no reader is a dead branch (`G8`, `G9`) |

## Decision

**Option B.**

- **The value.** `GeometrySource` = `{ const vn::Type* type; Vec3d size_mm; vn::String file; }`; `GeometryPlacement` =
  `{ Vec3d offset_mm; Vec3d rotation_deg; }`; `GeometrySpec` = `{ GeometrySource source; GeometryPlacement placement; }`.
  A primitive row reads `size_mm`; a file row reads `file`.
- **The table.** `GeometryTypeInfo` = `{ const vn::Type* type; vn::String token; span<const vn::String> file_extensions;
  uint8_t dimensions; ShapeFactory create; ShapeSizeReader size_of; }`. `geometryTypes()` returns the rows in surface
  order (`box`, `cylinder`, `sphere`, `mesh`). `geometryTypeOf()` / `geometryTypeFromToken()` / `geometryTypeOfShape()`
  answer the row for a descriptor, a token and a stored shape.
- **The builder.** `buildShape(source, portion)` resolves the row and delegates to its factory; `readShapeFile(file,
  portion)` is the one mesh reader, and `readRigidObject()` calls it. A command builds the shape before the document
  transaction, on a worker when the source is a file; a definition clone never pays for IO.
- **The body rule.** `addCollisionBody(IRigidBody&, shape, placement)` / `addVisualBody(...)` and their removal pair are
  the only append/remove rule; the owner wrappers (`addLink...`, `addObject...`) resolve the owner and install.
- **The commands.** `add_collision` / `remove_collision` and `add_visual` / `remove_visual`, each declared for both
  document types. The two add commands state ONE set: `shape` (a `Choice` over the table), optional `size`, optional
  `input`, `offset`, `rotation`, optional `owner`. The body answers `InvalidArguments` for the field the chosen row reads
  and is missing; that is the same exception `meshstudio`'s `simplify` states for a bound only the body can check.
- **The presentation.** One `GeometryEditForm` states a `GeometrySource` and a `GeometryPlacement`; the Collision and
  Visual pages each hold one. It reads no file, binds no material and owns no model.
- **The storage.** The model stays path-free. A stored mesh, BREP or point cloud is described by its `ShapeType` and its
  `tf`; the read half never claims a path it does not have.
- **The boundary.** BREP and point cloud are model classes without a create row. Adding one is one table row plus one
  reader branch; `RS19` states the trigger.

## Consequences

- Good: one shape, one placement, one builder. The visual and collision slots cannot disagree about what a geometry
  costs, what a refused build says, or which dimensions a kind reads.
- Good: a kind is named once, by the model's descriptor. `vn::Type::obtain()` makes that descriptor the same pointer in
  the kit, the plugin and a third-party consumer, so the table survives duplicated images.
- Good: the collision table now states the pose of every shape kind. It used to ask a primitive-only spec for the read
  half and print "—" for a mesh body's offset and rotation, although `tf()` was there.
- Bad / cost: the kit's `CollisionShape` / `CollisionSpec` / `collisionSpec()` are removed; the kit ABI moves to `5u`
  and every consumer is rebuilt. The product package's headers move with it.
- Bad / cost: the two add commands gain one `shape` token and lose the positional `size` (a script states
  `--shape box --size ...`); the canonical record of an old primitive call changes.
- Bad / cost: one `GeometryEditForm` now serves two pages, so a change to its layout is a change to both; the page owns
  what differs (the Remove verb, the material row) instead of the form.
- Trigger (when to reopen): a loader can create a `BrepShape` or a `PointCloud` from a file (add the `RS19` row), or a
  stored geometry must be edited in place rather than appended (`RS1`) - the second may need a source read that does not
  exist yet, because the model has no path to show.

## Evidence

- `src/robotics/core/sdk/vine/robotics/workcell/IRigidBody.hpp` - the two lists, the owners' interface.
- `src/robotics/core/sdk/vine/robotics/workcell/Visual.hpp`, `Collision.hpp` - both are `Shape` + `tf`; only the visual
  carries a material.
- `src/robotics/io/src/XmlIOBase.cpp` - `parseGeometry` / `exportGeometry` read and write primitives and triangle
  meshes for both `<visual>` and `<collision>`; there is no `brep` tag.
- `/home/sa/vmr/builder_base/include/vmr/builder_base/VShapeHelper.hpp`,
  `/home/sa/vmr/builder_base/src/VShapeTypeInfo.cpp`,
  `/home/sa/vmr/device_builder/src/gui/VLinkInfoPanel.cpp` - the reference's one shape vocabulary, one type table and one
  set of page functions over `Visual` and `Collision`.
- `src/fw/appfw/src/CommandManager.cpp` - set resolution: a typed call uses the default set, because the set token is a
  text token; a non-default set is unreachable from `fromValues`.
- `src/fw/appfw/sdk/vine/appfw/CommandArguments.hpp` - `setName()` is a read of the selected spelling, not a setter.
