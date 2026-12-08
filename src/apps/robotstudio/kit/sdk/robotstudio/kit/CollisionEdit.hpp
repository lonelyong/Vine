#pragma once

#include "kit_global.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include <vine/String.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/workcell/Collision.hpp>
#include <vine/robotics/workcell/IRigidBody.hpp>

/**
 * @brief The kit's collision-body vocabulary and its ONE body-level rule.
 *
 * @details
 * - THE BODY IS THE UNIFICATION, NOT THE OWNERS: a link and a scene rigid object are two different things - one is a
 *   member of a device DEFINITION, the other a scene INSTANCE - but both ARE `vn::robotics::workcell::IRigidBody`.
 *   So the primitive and the edit are stated against the body interface, and the owner-specific edits
 *   (`addLinkCollision()` in `DeviceEdit.hpp`, `addObjectCollision()` in `SceneEdit.hpp`) are only "resolve the owner,
 *   call this, install what the owner's container needs" (`G1`, `G13`, `G14`).
 * - Nothing here names a link, an object, a device or a workcell: a third body owner (a scanner's body, a device's own
 *   body if the model ever gives it one) joins by implementing `IRigidBody`, not by editing this header.
 * - A body carries no material and no name: it is geometry a collision check uses, which is why it is not a visual
 *   (`G1`, `G13`).
 */
namespace robotstudio::kit
{

/**
 * @brief The primitive a collision body is built from.
 *
 * @details
 * - The underlying type is part of the layout: the value crosses the `sdk/` surface inside `CollisionSpec`.
 * - The set is the model's own primitive family minus the cone and the ellipsoid: those two have no consumer in the
 *   builder and a collision shape is an approximation a box, a cylinder or a sphere states well enough (`G8`).
 */
enum class CollisionShape : std::uint8_t
{
    /// A box centred on its local origin.
    Box = 0,
    /// A cylinder on its local +Z axis, centred on its local origin.
    Cylinder,
    /// A sphere centred on its local origin.
    Sphere,
};

/**
 * @brief One collision body, as an edit states it.
 *
 * @details
 * - `size` is the shape's OWN full dimensions in millimetres: a box's width, height and depth; a cylinder's radius
 *   (`x`) and full height (`y`); a sphere's radius (`x`). A component the shape does not use is ignored, but it still
 *   has to be finite.
 * - `offset` / `rotation` place the body in its OWNER's base frame - the same convention `JointSpec` states:
 *   millimetres, and an extrinsic-XYZ rotation in degrees.
 */
struct ROBOTSTUDIO_KIT_API CollisionSpec {
    /// Which primitive the body is.
    CollisionShape shape{ CollisionShape::Box };
    /// The primitive's full dimensions in millimetres; see the struct note for the per-shape meaning.
    vn::math::Vec3d size{ 100.0, 100.0, 100.0 };
    /// Placement in the owner's base frame, millimetres.
    vn::math::Vec3d offset{ 0.0, 0.0, 0.0 };
    /// Orientation in the owner's base frame, degrees, extrinsic XYZ.
    vn::math::Vec3d rotation{ 0.0, 0.0, 0.0 };
};

/**
 * @brief Appends one collision body to a rigid body.
 *
 * @details
 * - THE ONE RULE EVERY OWNER SHARES: it validates the spec (finite values, a positive extent for every dimension the
 *   primitive reads), builds the primitive and composes its placement. An owner edit calls it instead of restating
 *   any of that (`G1`, `G6`).
 * - It mutates the body it is given and knows nothing about a definition, a scene or a container: the caller decides
 *   whether the body is a clone about to be installed or a live scene object whose document commits (`2.16`, `2.19`).
 * - It never touches a visual: a collision body is geometry of its own, and sharing a visual's shape would let one
 *   edit restate the other (`G13`).
 *
 * @param body The rigid body to grow; borrowed.
 * @param spec The primitive and its placement.
 * @return An empty sentence on success, or why the spec cannot state a body (the body is then unchanged).
 */
ROBOTSTUDIO_KIT_API vn::String addCollisionBody(vn::robotics::workcell::IRigidBody& body, const CollisionSpec& spec);

/**
 * @brief Removes one collision body from a rigid body.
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
 * @brief Reads one collision body in the vocabulary an edit states.
 *
 * @details
 * - The read half of `addCollisionBody()`: the same `CollisionSpec` a create takes is what a surface shows, so a body
 *   added through the builder and a body read from a package are described the same way (`G1`, `G4`).
 * - A shape the builder cannot create - a mesh, a BREP or a point cloud a package carries - answers nothing: the spec
 *   cannot state it, and inventing a box for it would misreport geometry that is really there (`G4`).
 * - The placement is decomposed the way `jointSpec()` decomposes a joint's: translation in millimetres and an
 *   extrinsic-XYZ rotation in degrees.
 *
 * @param collision The collision body to read; borrowed.
 * @return The spec, or nothing for an unset shape or a shape no primitive states.
 */
ROBOTSTUDIO_KIT_API std::optional<CollisionSpec> collisionSpec(const vn::robotics::workcell::Collision& collision);

/**
 * @brief The primitives a body may be built from, in the order a surface lists them.
 *
 * @details
 * - ONE ORDER FOR EVERY SURFACE: a picker, a table and a command's `Choice` list read this order instead of restating
 *   the enum's members, so a primitive added to the vocabulary appears everywhere it is offered (`G1`, `G6`).
 * - The storage belongs to the library and never changes, so the view may be kept as long as the program runs.
 *
 * @return The primitives; borrowed, valid for the program's lifetime.
 */
ROBOTSTUDIO_KIT_API std::span<const CollisionShape> collisionShapes() noexcept;

/**
 * @brief The stable token an argument, a record or a script names a primitive with.
 *
 * @details
 * - THE TOKEN IS NOT THE ENUM'S SPELLING: it is what a command line, a `Choice` list and a replayed record carry, so it
 *   is ASCII and never translated; a surface shows its own translated word beside it (`G4`).
 * - It is the one spelling: `add_collision`'s `shape` choice list, the form that dispatches it and any third-party
 *   caller read the token from here instead of restating "box" / "cylinder" / "sphere" (`G1`).
 *
 * @param shape The primitive; a value the enum does not define answers an empty token.
 * @return The token, or empty for a value outside the vocabulary.
 */
ROBOTSTUDIO_KIT_API vn::String collisionShapeName(CollisionShape shape);

/**
 * @brief The primitive a token names.
 *
 * @details
 * - The read half of `collisionShapeName()`; the match is exact, because the token is what that function spells and
 *   what an argument list carries (`G4`).
 *
 * @param name The token `collisionShapeName()` states.
 * @return The primitive, or nothing when the token names none.
 */
ROBOTSTUDIO_KIT_API std::optional<CollisionShape> collisionShapeFromName(const vn::String& name);

} // namespace robotstudio::kit
