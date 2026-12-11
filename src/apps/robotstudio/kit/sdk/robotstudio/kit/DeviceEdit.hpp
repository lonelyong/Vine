#pragma once

#include "kit_global.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>

#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/workcell/Device.hpp>

#include "GeometryEdit.hpp"

/**
 * @brief The kit's device-definition edits: build a definition, append a link, hand the result to the device.
 *
 * @details
 * - A device definition is immutable once `Device::init()` owns it, so an edit never mutates the live definition:
 *   it produces a NEW `DeviceData` from a deep clone, and the document installs it (`Device::init()` re-validates and
 *   re-poses). That is what keeps a refused edit from leaving the device half-changed (`G10`, `G11`).
 * - The functions never announce and never touch a document: the caller that installs the definition decides when the
 *   content change is broadcast (`ContentDocument::commitChange()` in the plugin).
 * - Names are the definition's identity: a link or a joint name must be non-empty and unique inside its device, and a
 *   refused edit answers the sentence instead of throwing (`G4`, N7 of `robotstudio.md`).
 */
namespace robotstudio::kit
{

/**
 * @brief The joint a new link hangs on.
 *
 * @details
 * - The underlying type is part of the layout: the value travels in `LinkSpec` through the installed `sdk/` surface.
 */
enum class LinkJoint : std::uint8_t
{
    /// A fixed connection (a flange, a tool plate); the joint has no degree of freedom.
    Fixed = 0,
    /// One revolute degree of freedom about the spec's axis.
    Revolute,
    /// One prismatic degree of freedom along the spec's axis.
    Prismatic,
};

/**
 * @brief One link to append to a device definition.
 *
 * @details
 * - `parent` is a LINK NAME, not a pointer: the definition is cloned first, so a pointer into the live definition would
 *   name an object the clone does not contain. An empty parent means "this link is the base link", which only a
 *   definition with no links can accept.
 * - `offset` places the new joint in the parent link's base frame (millimetres, the in-memory length unit); the new
 *   link's geometry would be expressed in that joint's frame.
 * - `axis` is used by a revolute or prismatic joint only and is normalised; leaving it zero keeps the default Z axis. A
 *   fixed joint ignores it.
 * - `lower` / `upper` are the joint limits in the variable's own unit (radians for a revolute joint, millimetres for a
 *   prismatic one); the default pair is unbounded, the same rule `DofInfo::isBounded()` states.
 */
struct ROBOTSTUDIO_KIT_API LinkSpec {
    /// The new link's name; non-empty and unique inside the device.
    vn::String name;
    /// The parent link's name; empty makes this the base link (an empty definition only).
    vn::String parent;
    /// The joint's name; empty derives `joint_<name>`.
    vn::String joint_name;
    /// The joint kind.
    LinkJoint joint{ LinkJoint::Fixed };
    /// Motion axis for a revolute / prismatic joint, in the joint frame.
    vn::math::Vec3d axis{ 0.0, 0.0, 1.0 };
    /// Joint placement in the parent link's base frame; an identity translation keeps them coincident.
    vn::math::Vec3d offset{ 0.0, 0.0, 0.0 };
    /// Lower joint limit in the variable's own unit; `lower < upper` states a bounded range.
    double lower{ 0.0 };
    /// Upper joint limit in the variable's own unit.
    double upper{ 0.0 };
};

/**
 * @brief A definition edit's answer: the new definition, whether it differs, or the sentence that refused it.
 *
 * @details
 * - `definition` is non-null exactly when the edit succeeded; it is a complete, topologically valid `DeviceData` the
 *   caller installs with `Device::init()`. The live definition is never touched by the edit itself.
 * - `changed` says whether the produced definition differs from the live one. An edit that states what is already
 *   there answers `changed == false` with a complete definition, and the caller must NOT install it: installing would
 *   replace every frame and dirty the document for nothing (`G3`, `G10`).
 * - `reason` is a complete English sentence when `definition` is null, and empty otherwise.
 */
struct ROBOTSTUDIO_KIT_API DefinitionEditResult {
    /// The new definition, or null when the edit refused.
    std::unique_ptr<vn::robotics::workcell::DeviceData> definition;
    /// true when `definition` differs from the live definition; false for a no-op or a refusal.
    bool changed{ false };
    /// Why the edit refused; empty on success.
    vn::String reason;
};

/**
 * @brief The editable state of one joint: where it sits, what it turns about, and how far it may turn.
 *
 * @details
 * - `axis` is in the joint's own frame and is normalized by the edit; a zero vector is refused for a movable joint.
 * - `lower` / `upper` are in the variable's own unit (radians for a revolute joint, millimetres for a prismatic one).
 *   `lower >= upper` is the model's sentinel for an unbounded joint, so an untouched pair stays (0, 0) and is unbounded.
 *   An INVERTED pair (`lower > upper`) is the same interval read backwards and the edit stores it ordered, so (0, 0) is
 *   the only spelling of "unbounded".
 * - `velocity_limit` / `acceleration_limit` are the degree of freedom's dynamic limits in the variable's own unit per
 *   second (and per second squared); zero is the model's "unset", the same sentinel `DofInfo` states. They describe a
 *   movable joint only: a fixed joint carries no degree of freedom and ignores them.
 * - `offset` and `rotation` are the joint's fixed transform in its parent link's base frame: `offset` in millimetres, and
 *   `rotation` in degrees as extrinsic XYZ (the UI's X / Y / Z rotation fields, applied X first).
 * - A fixed joint has no degree of freedom: its axis and limits are ignored, its pose is still editable.
 */
struct ROBOTSTUDIO_KIT_API JointSpec {
    /// Motion axis in the joint frame; normalized by the edit.
    vn::math::Vec3d axis{ 0.0, 0.0, 1.0 };
    /// Lower limit in the variable's unit; `lower >= upper` means unbounded.
    double lower{ 0.0 };
    /// Upper limit in the variable's unit.
    double upper{ 0.0 };
    /// Maximum velocity in the variable's unit per second; 0 means unset.
    double velocity_limit{ 0.0 };
    /// Maximum acceleration in the variable's unit per second squared; 0 means unset.
    double acceleration_limit{ 0.0 };
    /// Joint placement in the parent link's base frame, millimetres.
    vn::math::Vec3d offset{ 0.0, 0.0, 0.0 };
    /// Joint orientation in the parent link's base frame, degrees, extrinsic XYZ.
    vn::math::Vec3d rotation{ 0.0, 0.0, 0.0 };
};

/**
 * @brief Appends one link, and the joint that carries it, to a device definition.
 *
 * @details
 * - The device's current definition is deep-cloned first, so a refusal (a duplicate name, an unknown parent, a joint
 *   name already taken) costs nothing and changes nothing (`G10`).
 * - Appending a leaf cannot create a cycle, a second parent or a disconnected chain, so the produced definition passes
 *   `Device::init()`'s validation; the inverse (removing or re-wiring a link) is a different edit with its own rules.
 * - A link added to a definition with no links becomes the base link and takes no joint; that is the only way an empty
 *   definition becomes valid, and the only accepted use of an empty `parent`.
 *
 * @param device The device whose definition grows; borrowed and never modified.
 * @param spec   The link, its parent and the joint that carries it.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult addLink(const vn::robotics::workcell::Device& device, const LinkSpec& spec);

/**
 * @brief Reads one joint's editable state, including the pose the UI shows as XYZ + RPY.
 *
 * @details
 * - The fixed transform is decomposed as extrinsic XYZ (see `JointSpec::rotation`), the same convention the edit
 *   composes, so a read followed by a write of the unchanged values is a no-op.
 * - A joint with no degree of freedom (a flange) answers the default axis and limits; its pose is still read.
 * - A multi-degree-of-freedom joint answers its first degree of freedom; `setJoint()` refuses such a joint, because one
 *   axis/limit pair cannot state several degrees of freedom.
 *
 * @param joint The joint to read; borrowed.
 * @return The joint's editable state.
 */
ROBOTSTUDIO_KIT_API JointSpec jointSpec(const vn::robotics::workcell::Joint& joint);

/**
 * @brief Replaces one joint's axis, travel limits, dynamic limits and fixed transform in a complete new definition.
 *
 * @details
 * - The same rule as `addLink()`: the live definition is cloned, the edit is validated, and only a complete valid
 *   definition is returned; a refusal leaves the live device untouched (`G10`, `G11`).
 * - A joint with more than one degree of freedom is refused: `JointSpec` states one axis and one limit pair, and
 *   applying them to every degree of freedom would silently rewrite a planar joint (`G4`).
 * - Re-writing the values a joint already has answers `changed == false`; it is not a refusal, and the caller must not
 *   install the definition.
 * - A limit pair stated backwards is ordered, not refused: `[10, -10]` is the interval `[-10, 10]`, and the model reads
 *   `lower >= upper` as unbounded, so storing it as given would drop the range the user stated (2.28).
 *
 * @param device     The device whose definition is edited; borrowed and never modified.
 * @param joint_name The joint to edit; must exist in the definition.
 * @param spec       The new editable state.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setJoint(const vn::robotics::workcell::Device& device, const vn::String& joint_name,
                                            const JointSpec& spec);

/**
 * @brief Renames one link of a device definition.
 *
 * @details
 * - A link name is the definition's identity for a parent reference and a file's `<link>` name, so it must stay
 *   non-empty and unique; the joint names are not touched (a frame name is independent of its link's name, the rule
 *   the reference builder states).
 * - The current name is answered as `changed == false`.
 *
 * @param device    The device whose definition is edited; borrowed and never modified.
 * @param link_name The link to rename.
 * @param new_name  The new name; non-empty and unused.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult renameLink(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                                              const vn::String& new_name);

/**
 * @brief Removes one link, and the joint that carries it, from a device definition.
 *
 * @details
 * - The base link is the chain's root and is refused; a link with child links is refused until they are removed first,
 *   which is the reference builder's rule and keeps the definition a single connected chain (`G4`).
 * - The joint whose child is the removed link leaves with it: a joint without its child would reference a link the
 *   definition no longer contains.
 *
 * @param device    The device whose definition is edited; borrowed and never modified.
 * @param link_name The link to remove.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult removeLink(const vn::robotics::workcell::Device& device, const vn::String& link_name);

/**
 * @brief Moves one link under another parent by re-pointing the joint that carries it.
 *
 * @details
 * - A link's parent IS the parent side of the joint that carries it: the definition holds no second place naming a
 *   parent, so the edit changes that joint's parent link and nothing else (`G1`). The joint object, its name, axis and
 *   limits survive, and the moved link keeps its name, geometry and child links.
 * - The joint's fixed transform is NOT recomposed: `JointSpec` states it in the PARENT LINK's base frame, so the same
 *   numbers now place the joint in the new parent's frame and the subtree moves with it. That is the honest answer -
 *   keeping the world pose would need a pose the definition does not carry (`G4`).
 * - The base link has no carrying joint and is refused. A parent that is the link itself or one of its descendants is
 *   refused, because that would close a cycle, which `Device::init()` rejects (`G10`).
 * - Re-pointing the joint at the parent it already names answers `changed == false`.
 *
 * @param device      The device whose definition is edited; borrowed and never modified.
 * @param link_name   The link to move; must exist and must not be the base link.
 * @param parent_name The link that becomes its parent; must exist and must not sit below it.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setLinkParent(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                                                 const vn::String& parent_name);

/**
 * @brief Replaces the definition's metadata as one value.
 *
 * @details
 * - THE METADATA IS ONE VALUE, NOT A SET OF SETTERS: a caller reads `Device::metadata()`, changes the fields it edits
 *   and states the whole struct back, so a field the caller does not know about (a timestamp, the length unit the loader
 *   normalized) survives instead of being reset by omission (`G1`, `G4`).
 * - Any string is accepted: the device package stores the metadata verbatim (`XmlIOBase::exportDeviceMetadata`), and
 *   this edit does not invent an identity rule the file format does not have (`G4`). The device's DISPLAY name - the
 *   scene object's name - is not this field and is not touched.
 * - The recorded IK solver type travels with the metadata: `MotionDevice::init()` applies it when the edit's definition
 *   is installed, so the choice takes effect on the installed device, not only after a re-open (`2.45`).
 * - Stating what the definition already carries answers `changed == false`.
 *
 * @param device   The device whose definition is edited; borrowed and never modified.
 * @param metadata The complete metadata to store.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setMetadata(const vn::robotics::workcell::Device& device,
                                               const vn::robotics::workcell::DeviceMetadata& metadata);

/**
 * @brief Replaces the definition's additional (misc) parameter map as one value.
 *
 * @details
 * - The map is the file's `<additional_parameters>` block, written verbatim and never parsed: a tool or a customer
 *   stores strings there, so the edit checks only the one thing the file format cannot represent - an empty key - and
 *   leaves every value untouched (`G4`).
 * - Replacing the whole map is the one rule: a second "set one key" verb would be a second way to state the same map,
 *   and the panel that edits it already holds every row (`G1`).
 * - Stating the map the definition already carries answers `changed == false`.
 *
 * @param device     The device whose definition is edited; borrowed and never modified.
 * @param parameters The complete key/value map to store; a key must be non-empty.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setAdditionalParameters(
  const vn::robotics::workcell::Device& device, const vn::robotics::workcell::DeviceData::AdditionalParameters& parameters);

/**
 * @brief Appends one collision geometry to a link's rigid body.
 *
 * @details
 * - The same rule as every other definition edit: the live definition is cloned, the body rule runs on the clone, and
 *   only a complete valid definition is returned; a refusal leaves the live device untouched (`G10`, `G11`).
 * - The BODY edit itself is `addCollisionBody()`'s (`GeometryEdit.hpp`): this function is the owner half - it resolves
 *   the link, edits the clone and answers the install, so a link body and a scene object body append the same way
 *   (`G1`).
 * - The shape is already built: a file-backed geometry was read before this call, so a definition clone never pays for
 *   IO (`G3`, `G10`).
 * - The edit never touches the link's visuals: a collision body is geometry of its own, and sharing a visual's shape
 *   would let one edit restate the other (`G1`, `G13`).
 *
 * @param device    The device whose definition is edited; borrowed and never modified.
 * @param link_name The link that receives the geometry; must exist in the definition.
 * @param shape     The built shape; null is refused.
 * @param placement Where it sits in the link's base frame.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult addLinkCollision(const vn::robotics::workcell::Device& device,
                                                    const vn::String& link_name,
                                                    const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                    const GeometryPlacement& placement);

/**
 * @brief Appends one visual geometry to a link's rigid body.
 *
 * @details
 * - The visual counterpart of `addLinkCollision()`: the same clone-and-install rule, appending to
 *   `IRigidBody::visuals()` instead of `collisions()`.
 * - It states no material: binding a library entry is `assignVisualMaterial()`'s separate edit, with its own
 *   usage rule (`G1`, `G6`).
 *
 * @param device    The device whose definition is edited; borrowed and never modified.
 * @param link_name The link that receives the geometry; must exist in the definition.
 * @param shape     The built shape; null is refused.
 * @param placement Where it sits in the link's base frame.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult addLinkVisual(const vn::robotics::workcell::Device& device,
                                                 const vn::String& link_name,
                                                 const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                 const GeometryPlacement& placement);

/**
 * @brief Removes one collision geometry from a link's rigid body.
 *
 * @details
 * - The body is addressed by its index in `Link::collisions()`, the order the link information panel lists, so
 *   the panel's selected row and the edit name the same body.
 * - An index outside the link's list is refused; the edit touches no other body and no visual. The body half is
 *   `removeCollisionBody()`'s (`GeometryEdit.hpp`).
 *
 * @param device          The device whose definition is edited; borrowed and never modified.
 * @param link_name       The link that loses the geometry; must exist in the definition.
 * @param collision_index The geometry's index in the link's collision list.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult removeLinkCollision(const vn::robotics::workcell::Device& device,
                                                       const vn::String& link_name, std::size_t collision_index);

/**
 * @brief Removes one visual geometry from a link's rigid body.
 *
 * @details
 * - The visual counterpart of `removeLinkCollision()`: the index is the order `Link::visuals()` lists.
 *
 * @param device       The device whose definition is edited; borrowed and never modified.
 * @param link_name    The link that loses the geometry; must exist in the definition.
 * @param visual_index The geometry's index in the link's visual list.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult removeLinkVisual(const vn::robotics::workcell::Device& device,
                                                    const vn::String& link_name, std::size_t visual_index);

/**
 * @brief Replaces one collision geometry of a link's rigid body, keeping its index.
 *
 * @details
 * - The same rule as every other definition edit: the live definition is cloned, the body rule runs on the clone, and
 *   only a complete valid definition is returned (`2.16`, `G10`).
 * - The BODY edit is `setCollisionBody()`'s (`GeometryEdit.hpp`); this function is the owner half - it resolves the
 *   link, refuses an index the body does not have, edits the clone and answers the install (`G1`).
 * - A replacement that states what the body already holds answers `changed == false`, so a surface that commits its
 *   form twice does not dirty the document (`G4`). A stored mesh has no dimensions to compare, so stating one is
 *   always a change (`N` in `robotstudio.md`).
 *
 * @param device          The device whose definition is edited; borrowed and never modified.
 * @param link_name       The link whose body is edited; must exist in the definition.
 * @param collision_index The geometry's index in the link's collision list, the order a surface lists.
 * @param shape           The built shape; null is refused.
 * @param placement       The geometry's placement in the link's base frame.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setLinkCollision(const vn::robotics::workcell::Device& device,
                                                    const vn::String& link_name, std::size_t collision_index,
                                                    const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                    const GeometryPlacement& placement);

/**
 * @brief Replaces one visual geometry of a link's rigid body, keeping its index and its material.
 *
 * @details
 * - The visual counterpart of `setLinkCollision()`: the same clone-and-install rule and the same in-place body rule.
 * - The visual keeps what it draws with: the library entry it names is `assignVisualMaterial()`'s edit, so replacing
 *   its shape changes neither `material()` nor `materialName()` (`G1`, `G6`).
 *
 * @param device       The device whose definition is edited; borrowed and never modified.
 * @param link_name    The link whose body is edited; must exist in the definition.
 * @param visual_index The geometry's index in the link's visual list, the order a surface lists.
 * @param shape        The built shape; null is refused.
 * @param placement    The geometry's placement in the link's base frame.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setLinkVisual(const vn::robotics::workcell::Device& device,
                                                 const vn::String& link_name, std::size_t visual_index,
                                                 const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                 const GeometryPlacement& placement);

/**
 * @brief One entry of a device's material library, as an edit states it.
 *
 * @details
 * - `name` is the identity a visual references through `Visual::materialName()` and the name `DeviceIO` writes with the
 *   entry, so it must be non-empty and unique inside the device.
 * - `color` is a linear RGBA value in 0..1; the edit creates a `models::ColorMaterial`, which is the one material kind
 *   the device package round-trips today.
 */
struct ROBOTSTUDIO_KIT_API MaterialSpec {
    /// The material's name; non-empty and unique inside the device.
    vn::String name;
    /// Base colour (linear RGBA, 0..1).
    vn::Colorf color{ 1.0f, 1.0f, 1.0f, 1.0f };
};

/**
 * @brief Adds one colour material to a device's material library.
 *
 * @details
 * - The same rule as every other definition edit: the live definition is cloned, the edit validates its own name and
 *   colour, and a refusal leaves the live device untouched (`G10`, `G11`).
 * - The new material is not referenced by any visual yet; binding a visual to it is `assignVisualMaterial()`, so this
 *   edit cannot change what the picture shows.
 *
 * @param device The device whose library grows; borrowed and never modified.
 * @param spec   The material's name and colour.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult addMaterial(const vn::robotics::workcell::Device& device, const MaterialSpec& spec);

/**
 * @brief Removes one material from a device's material library.
 *
 * @details
 * - A material a link visual references is refused: removing it would leave the visual naming an entry the device no
 *   longer contains, which the reference builder also refuses (`G4`). The sentence names the first such link.
 *
 * @param device The device whose library is edited; borrowed and never modified.
 * @param name   The material to remove.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult removeMaterial(const vn::robotics::workcell::Device& device, const vn::String& name);

/**
 * @brief Replaces one colour material's base colour, keeping every visual that references it pointing at the new value.
 *
 * @details
 * - The material object in the live definition is SHARED by every visual that references it (the clone copies the
 *   intrusive pointer), so the edit copies the object instead of mutating it: the new definition gets a new
 *   `ColorMaterial`, and every visual whose name or pointer named the old one is rebound to it. Without that rebind the
 *   installed definition would keep drawing the old colour from the shared object, and mutating in place would change
 *   the live device without a commit (`P11`).
 * - A material that is not a `models::ColorMaterial` is refused: one colour cannot state a Phong or PBR material's
 *   surface (`G4`).
 * - Re-stating the colour a material already has answers `changed == false`. The comparison is at the 8-bit precision
 *   a form states, so opening a row whose package colour is a float and applying the fields unchanged is not an edit.
 *
 * @param device The device whose library is edited; borrowed and never modified.
 * @param name   The material to recolour.
 * @param color  The new base colour (linear RGBA, 0..1).
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setMaterialColor(const vn::robotics::workcell::Device& device, const vn::String& name,
                                                    const vn::Colorf& color);

/**
 * @brief Counts the visuals of one device that reference a material by pointer or by name.
 *
 * @details
 * - The ONE definition of "a visual uses this material": `removeMaterial` refuses a used entry through it, and the
 *   material panel shows the same count, so the picture and the refusal cannot disagree (`G1`).
 * - A visual references an entry by name (`Visual::materialName()`) and usually also holds the resolved pointer; either
 *   match counts, because a definition built by hand may carry only one of the two.
 *
 * @param device The device to inspect; borrowed.
 * @param name   The library entry's name.
 * @return How many link visuals reference the entry; 0 for an unknown name or an uninitialised device.
 */
ROBOTSTUDIO_KIT_API std::size_t materialUseCount(const vn::robotics::workcell::Device& device, const vn::String& name);

/**
 * @brief Binds one visual of a link to an entry of the device's material library.
 *
 * @details
 * - A visual states its surface with two facts: `Visual::materialName()` is the name a package round-trips, and
 *   `Visual::material()` is the object the renderer draws. This edit writes both from the library entry, so an assigned
 *   visual is saved with the entry's name and drawn with the entry's current colour (`P11`).
 * - Only the addressed visual changes. A definition whose link visuals share one material is a property of THAT
 *   definition, not a rule this edit may assume: the reference builder assigns per visual, and so does this (`G4`).
 * - A visual that already names the entry AND resolves to its object answers `changed == false`; one that names it but
 *   holds a stale or missing object is repaired, because half a binding is not the settled state.
 * - An entry that carries no material object is refused: binding a visual to nothing would answer success while the
 *   picture still had no surface (`G4`).
 *
 * @param device        The device whose definition is edited; borrowed and never modified.
 * @param link_name     The link owning the visual; must exist in the definition.
 * @param visual_index  The visual's index in `Link::visuals()`, the order the link information panel lists.
 * @param material_name The library entry to bind; non-empty and present in the library.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult assignVisualMaterial(const vn::robotics::workcell::Device& device,
                                                        const vn::String& link_name, std::size_t visual_index,
                                                        const vn::String& material_name);

} // namespace robotstudio::kit
