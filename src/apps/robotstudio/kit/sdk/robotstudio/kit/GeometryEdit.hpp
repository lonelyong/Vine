#pragma once

#include "kit_global.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include <vine/String.hpp>
#include <vine/Type.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Shape.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/robotics/workcell/IRigidBody.hpp>

/**
 * @brief The kit's geometry vocabulary: one shape and one placement, shared by a visual and a collision.
 *
 * @details
 * - A GEOMETRY IS A SHAPE AND A POSE. `Visual` and `Collision` are two ROLES a geometry plays: the model gives both a
 *   `Shape` and a `tf`, and a visual additionally binds a material. The role is the body's slot, never a property of
 *   the geometry, which is why one vocabulary states both (`G1`, `G13`).
 * - THE BODY IS THE UNIFICATION, NOT THE OWNERS: a device `Link` and a scene `RigidObject` are different things but
 *   both ARE `vn::robotics::workcell::IRigidBody`. The append/remove verbs take the body interface, and the owner
 *   edits (`DeviceEdit.hpp`, `SceneEdit.hpp`) only resolve the owner and install what its container needs.
 * - A TYPE IS A MODEL CLASS, AND THE TABLE IS THE VOCABULARY: `GeometryTypeInfo::type` is the model's own descriptor
 *   (`vn::models::Box::desc()`, ...), so no second enumeration names a shape kind (`G1`). The table states what this
 *   build can CREATE (a token, a factory, which dimensions it reads, its file filters); the model's `ShapeType` stays
 *   the answer to "what is this shape" and covers kinds this build cannot create (`G9`).
 * - A FILE IS A SOURCE, NOT A SHAPE FIELD: the model's `Mesh` carries no path, so a stored shape does not remember
 *   which file it came from. The path lives in `GeometrySource` while the user is creating, and the IO owns it
 *   afterwards (`G1`, `G14`).
 */
namespace robotstudio::kit
{

/// The `size_mm` component a primitive reads; the bits a `GeometryTypeInfo` states.
inline constexpr std::uint8_t kDimensionX = 1u;
/// The `size_mm` component a primitive reads; the bits a `GeometryTypeInfo` states.
inline constexpr std::uint8_t kDimensionY = 2u;
/// The `size_mm` component a primitive reads; the bits a `GeometryTypeInfo` states.
inline constexpr std::uint8_t kDimensionZ = 4u;

/**
 * @brief Where a geometry sits in its owner's base frame.
 *
 * @details
 * - The placement is the ONE convention `JointSpec` states: translation in millimetres and an extrinsic-XYZ rotation
 *   in degrees (X applied first), so a body and a joint cannot read the same numbers differently (`G6`).
 * - It is a value, not a transform: a caller states the six numbers a form shows, and the kit composes the `tf` once.
 */
struct ROBOTSTUDIO_KIT_API GeometryPlacement {
    /// Translation in the owner's base frame, millimetres.
    vn::math::Vec3d offset_mm{ 0.0, 0.0, 0.0 };
    /// Orientation in the owner's base frame, degrees, extrinsic XYZ.
    vn::math::Vec3d rotation_deg{ 0.0, 0.0, 0.0 };
};

/**
 * @brief Which shape to make, as a create states it.
 *
 * @details
 * - `type` names one row of `geometryTypes()`; a type the table does not hold is refused by `buildShape()` with a
 *   sentence, so a caller can state a model class this build cannot create without reaching an invalid shape.
 * - A primitive row reads `size_mm` (the full dimensions in millimetres; a component the shape does not use is
 *   ignored). A file row reads `file` and ignores `size_mm`.
 * - The default is a null type, not a guessed box: a caller that states nothing is refused instead of silently getting
 *   100 mm of geometry (`G4`).
 */
struct ROBOTSTUDIO_KIT_API GeometrySource {
    /// The model class this source makes, or null when nothing was stated.
    const vn::Type* type{ nullptr };
    /// Full dimensions in millimetres; read by a primitive row.
    vn::math::Vec3d size_mm{ 0.0, 0.0, 0.0 };
    /// File the row reads; read by a file row.
    vn::String file;
};

/**
 * @brief One geometry an edit states: its source and its placement.
 *
 * @details
 * - This is the value a form fills and a command carries; it is NOT what is installed. A command builds the shape
 *   first (`buildShape()`, on a worker when the source is a file) and appends it together with the placement, so the
 *   document transaction never reads a file (`G3`, `G10`).
 */
struct ROBOTSTUDIO_KIT_API GeometrySpec {
    /// Which shape to make.
    GeometrySource source;
    /// Where it sits in its owner's base frame.
    GeometryPlacement placement;
};

/**
 * @brief The answer of building a shape: the shape, or the sentence that refused it.
 *
 * @details
 * - Exactly one half is set: a shape on success, a reason on failure. The conversion names the success case so a
 *   caller does not read the pointer by convention.
 */
struct ROBOTSTUDIO_KIT_API ShapeBuildResult {
    /// The built shape; null when the build refused.
    vn::intrusive_ptr<vn::models::Shape> shape;
    /// Why the build refused; empty on success.
    vn::String reason;

    /**
     * @brief Whether a shape was built.
     *
     * @return true when `shape` is set.
     */
    explicit operator bool() const noexcept
    {
        return shape != nullptr;
    }
};

/// One row's factory: makes the shape, or answers why it cannot.
using ShapeFactory = ShapeBuildResult (*)(const GeometrySource& source, vn::progress::ProgressRange portion);

/// One row's size reader: answers a stored primitive's dimensions, or nothing for a kind it does not state.
using ShapeSizeReader = std::optional<vn::math::Vec3d> (*)(const vn::models::Shape& shape);

/**
 * @brief One row of the kit's geometry vocabulary.
 *
 * @details
 * - The row is DATA: a picker, a command's `Choice` list, the form and the builder read it instead of restating the
 *   set, so adding a geometry kind is one row plus one factory (`G9`).
 * - `token` is the stable ASCII spelling an argument, a record and a script carry; a surface shows its own translated
 *   word beside it (`G4`).
 * - `file_extensions` is empty for a primitive row. A non-empty list means the row reads `GeometrySource::file` and a
 *   surface should offer a picker with exactly this list.
 * - `dimensions` is the OR of `kDimensionX` / `kDimensionY` / `kDimensionZ` a primitive row reads; zero for a file row.
 * - `create` states how this build makes the shape. It is the per-row factory, so `buildShape()` has no switch.
 * - `size_of` is the read half a table shows: a primitive row answers its stored dimensions, a file row answers
 *   nothing. It is nullable so a row that has no size does not pretend to.
 */
struct ROBOTSTUDIO_KIT_API GeometryTypeInfo {
    /// The model class this row creates.
    const vn::Type* type{ nullptr };
    /// The stable token an argument or a record names this row with.
    vn::String token;
    /// Extensions a file row's picker offers; empty for a primitive row.
    std::span<const vn::String> file_extensions;
    /// The `size_mm` components a primitive row reads; zero for a file row.
    std::uint8_t dimensions{ 0 };
    /// Builds the shape, or answers why it cannot.
    ShapeFactory create{ nullptr };
    /// Reads a stored primitive's dimensions, or nothing for a shape this row does not state.
    ShapeSizeReader size_of{ nullptr };
};

/**
 * @brief The geometry kinds this build can create, in the order a surface lists them.
 *
 * @details
 * - ONE ORDER FOR EVERY SURFACE: the form's picker, `add_collision` / `add_visual`'s `Choice` list and the builder all
 *   read this table, so a kind added here is offered everywhere without a second spelling (`G1`, `G6`).
 * - The table is the CREATE vocabulary, not the model's shape family: a shape a package carries (a BREP, a point
 *   cloud) still shows its own `ShapeType`, but no row offers it until this build can make one (`G8`, `G9`).
 * - The storage belongs to the library and never changes, so the view may be kept as long as the program runs.
 *
 * @return The rows; borrowed, valid for the program's lifetime.
 */
ROBOTSTUDIO_KIT_API std::span<const GeometryTypeInfo> geometryTypes() noexcept;

/**
 * @brief The row a model class names, or null.
 *
 * @param type The model descriptor; may be null.
 * @return The row, or null when this build cannot create that class.
 */
ROBOTSTUDIO_KIT_API const GeometryTypeInfo* geometryTypeOf(const vn::Type* type) noexcept;

/**
 * @brief The row whose type a stored shape belongs to, or null.
 *
 * @details
 * - The dynamic type is asked of the shape and matched with `isSubclassOf`, so a `TriangleMesh` is the `Mesh` row and
 *   a kind the table does not offer answers null (`2.33`).
 *
 * @param shape The stored shape; borrowed.
 * @return The row, or null when no row states that class.
 */
ROBOTSTUDIO_KIT_API const GeometryTypeInfo* geometryTypeOfShape(const vn::models::Shape& shape) noexcept;

/**
 * @brief The row a token names, or null.
 *
 * @details
 * - The token is what an argument, a record and a script carry; the match is exact, because `GeometryTypeInfo::token`
 *   is its one spelling (`G4`).
 *
 * @param token The token a surface or a record carries.
 * @return The row, or null when no row spells that token.
 */
ROBOTSTUDIO_KIT_API const GeometryTypeInfo* geometryTypeFromToken(const vn::String& token) noexcept;

/**
 * @brief Builds one shape from a source, or answers why it cannot.
 *
 * @details
 * - It resolves the row, then delegates to that row's factory: a primitive validates the dimensions it reads and
 *   constructs the model shape; a file row reads the file (through `readShapeFile()`), which may be slow and takes the
 *   portion a worker reports into.
 * - It reads no body and installs nothing: the caller decides whether the shape goes into a definition clone or a live
 *   scene object (`2.16`, `2.19`).
 * - A source whose type is not a row, a primitive with a non-positive dimension it reads, and a file row with no path
 *   are refused with a sentence; no half-built shape is returned (`G4`).
 *
 * @param source  The type and the values the row reads; borrowed.
 * @param portion The progress range a file read reports into; empty runs unobserved.
 * @return The shape, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API ShapeBuildResult buildShape(const GeometrySource& source, vn::progress::ProgressRange portion = {});

/**
 * @brief Reads one mesh file as a shape, or answers why it cannot.
 *
 * @details
 * - This is the ONE mesh door the kit states: `readRigidObject()` and a Mesh geometry row both call it, so the file's
 *   formats, its unit scaling and its error sentence are stated once (`G1`).
 * - The loader's own extension set is what a picker offers; a caller does not restate it.
 *
 * @param file    The mesh file's path.
 * @param portion The progress range the read reports into; empty runs unobserved.
 * @return The mesh, or the sentence that refused it.
 */
ROBOTSTUDIO_KIT_API ShapeBuildResult readShapeFile(const vn::String& file, vn::progress::ProgressRange portion = {});

/**
 * @brief Reads a stored shape's dimensions in millimetres, when its row states them.
 *
 * @param shape The stored shape; borrowed.
 * @return The full dimensions (box width/height/depth, cylinder or cone radius/height, sphere radius, ellipsoid
 *         semi-axes), or nothing for a kind whose geometry is not a primitive this build states.
 */
ROBOTSTUDIO_KIT_API std::optional<vn::math::Vec3d> geometrySize(const vn::models::Shape& shape);

/**
 * @brief Reads a stored geometry's placement in the vocabulary an edit states.
 *
 * @details
 * - THE POSE IS THE BODY'S, NOT THE SHAPE'S: every kind carries a `tf`, so a surface states offset/rotation for a
 *   primitive, a mesh, a BREP and a point cloud alike. Asking a primitive spec for it would hide the pose of a kind no
 *   primitive states (`G4`).
 * - The decomposition is `JointSpec`'s: translation in millimetres and an extrinsic-XYZ rotation in degrees.
 *
 * @param tf The stored geometry's transform, in its owner's base frame.
 * @return The placement.
 */
ROBOTSTUDIO_KIT_API GeometryPlacement geometryPlacement(const vn::math::Isometry3d& tf);

/**
 * @brief Appends one collision geometry to a rigid body.
 *
 * @details
 * - THE ONE RULE EVERY OWNER SHARES: it checks the placement is finite, composes the `tf` from the placement and appends
 *   the shape to `IRigidBody::collisions()`. An owner edit calls it instead of restating any of that.
 * - It never reads a file: the shape is already built (`buildShape()`), so a worker read happens before the document
 *   transaction and a definition clone never pays for IO (`G3`, `G10`).
 * - It never touches a visual: a collision body is geometry of its own, and sharing a visual's shape would let one edit
 *   restate the other (`G13`).
 *
 * @param body      The rigid body to grow; borrowed.
 * @param shape     The built shape; null is refused.
 * @param placement Where it sits in the body's base frame.
 * @return An empty sentence on success, or why the body cannot take it (the body is then unchanged).
 */
ROBOTSTUDIO_KIT_API vn::String addCollisionBody(vn::robotics::workcell::IRigidBody& body,
                                                const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                const GeometryPlacement& placement);

/**
 * @brief Appends one visual geometry to a rigid body.
 *
 * @details
 * - The visual counterpart of `addCollisionBody()`: the same shape and placement, appended to `IRigidBody::visuals()`.
 * - It states no material. A material is a separate edit (`assign_visual_material`) with its own library-usage rule, so
 *   binding one here would be a second answer to "which entry may a visual use" (`G1`, `G6`).
 *
 * @param body      The rigid body to grow; borrowed.
 * @param shape     The built shape; null is refused.
 * @param placement Where it sits in the body's base frame.
 * @return An empty sentence on success, or why the body cannot take it (the body is then unchanged).
 */
ROBOTSTUDIO_KIT_API vn::String addVisualBody(vn::robotics::workcell::IRigidBody& body,
                                            const vn::intrusive_ptr<vn::models::Shape>& shape,
                                            const GeometryPlacement& placement);

/**
 * @brief Removes one collision geometry from a rigid body.
 *
 * @details
 * - The body is addressed by its index in `IRigidBody::collisions()`, the order a surface lists; an index outside the
 *   list is refused and nothing else changes.
 *
 * @param body            The rigid body to shrink; borrowed.
 * @param collision_index The body's index in the list.
 * @return An empty sentence on success, or why nothing was removed.
 */
ROBOTSTUDIO_KIT_API vn::String removeCollisionBody(vn::robotics::workcell::IRigidBody& body, std::size_t collision_index);

/**
 * @brief Removes one visual geometry from a rigid body.
 *
 * @details
 * - The visual counterpart of `removeCollisionBody()`: the index is the order `IRigidBody::visuals()` lists.
 *
 * @param body         The rigid body to shrink; borrowed.
 * @param visual_index The body's index in the list.
 * @return An empty sentence on success, or why nothing was removed.
 */
ROBOTSTUDIO_KIT_API vn::String removeVisualBody(vn::robotics::workcell::IRigidBody& body, std::size_t visual_index);

/**
 * @brief Replaces the shape and the placement of one collision geometry, keeping its index.
 *
 * @details
 * - IN PLACE, NOT REMOVE PLUS APPEND: the index is the row every surface addresses, so an edit of an existing body
 *   writes that entry; moving the geometry to the end of the list would renumber every row after it (`G1`, `G4`).
 * - THE SAME TWO FACTS AS `addCollisionBody()`: a shape already built and a placement - a geometry is a shape and a
 *   pose (`2.36`), so editing one states no third fact.
 * - IT DOES NOT ANSWER "DID ANYTHING CHANGE": an owner edit compares the stored geometry with the stated one
 *   (`detail::statesSameGeometry()`) and answers `changed == false` itself, so this rule only states what a
 *   replacement IS.
 *
 * @param body            The rigid body to edit; borrowed.
 * @param collision_index The geometry's index in `IRigidBody::collisions()`, the order a surface lists.
 * @param shape           The built shape; null is refused.
 * @param placement       The geometry's placement in the body's base frame.
 * @return An empty sentence on success, or why the body cannot take it (the body is then unchanged).
 */
ROBOTSTUDIO_KIT_API vn::String setCollisionBody(vn::robotics::workcell::IRigidBody& body, std::size_t collision_index,
                                                const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                const GeometryPlacement& placement);

/**
 * @brief Replaces the shape and the placement of one visual geometry, keeping its index and its material.
 *
 * @details
 * - The visual counterpart of `setCollisionBody()`: the same in-place rule over `IRigidBody::visuals()`.
 * - A VISUAL KEEPS WHAT IT DRAWS WITH: this writes the shape and the transform only; the library entry a visual names
 *   belongs to `assign_visual_material`, with its own usage rule, so replacing a shape never unbinds a material
 *   (`G1`, `G6`).
 *
 * @param body         The rigid body to edit; borrowed.
 * @param visual_index The geometry's index in `IRigidBody::visuals()`, the order a surface lists.
 * @param shape        The built shape; null is refused.
 * @param placement    The geometry's placement in the body's base frame.
 * @return An empty sentence on success, or why the body cannot take it (the body is then unchanged).
 */
ROBOTSTUDIO_KIT_API vn::String setVisualBody(vn::robotics::workcell::IRigidBody& body, std::size_t visual_index,
                                            const vn::intrusive_ptr<vn::models::Shape>& shape,
                                            const GeometryPlacement& placement);

} // namespace robotstudio::kit
