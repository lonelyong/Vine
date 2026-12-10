#include <robotstudio/kit/DeviceEdit.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>

#include <vine/Color.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/workcell/Collision.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>

#include "GeometryBuild.hpp"

namespace robotstudio::kit
{

namespace
{

/**
 * @brief Answers a refused edit with its sentence.
 *
 * @param reason The complete sentence to show.
 * @return A result carrying no definition.
 */
DefinitionEdit refuse(vn::String reason)
{
    return { nullptr, false, std::move(reason) };
}

/// The kit's pose convention and finiteness checks are the shared private half of a body edit (`PoseConvention.hpp`,
/// `GeometryBuild.hpp`): a joint and a geometry read one set of them.
using detail::isFinite;

/**
 * @brief Maps a link's joint kind to the frame type the model stores.
 *
 * @param joint The kit's joint kind.
 * @return The frame type.
 */
vn::robotics::kinematics::FrameType frameTypeOf(LinkJoint joint)
{
    switch (joint) {
        case LinkJoint::Revolute:
            return vn::robotics::kinematics::FrameType::RevoluteJoint;
        case LinkJoint::Prismatic:
            return vn::robotics::kinematics::FrameType::PrismaticJoint;
        case LinkJoint::Fixed:
        default:
            return vn::robotics::kinematics::FrameType::Fixed;
    }
}

/**
 * @brief Maps a link's joint kind to its single DoF's motion type.
 *
 * @param joint The kit's joint kind; a fixed joint has no DoF and is never asked.
 * @return The DoF motion type.
 */
vn::robotics::kinematics::DofType dofTypeOf(LinkJoint joint)
{
    return joint == LinkJoint::Prismatic ? vn::robotics::kinematics::DofType::PrismaticJoint
                                         : vn::robotics::kinematics::DofType::RevoluteJoint;
}

/**
 * @brief Whether one visual references a material library entry, by its resolved pointer or by its name.
 *
 * @details
 * - A definition loaded from a package carries both facts (`XmlIOBase` sets the name and the resolved object); one built
 *   by hand may carry only one of them, so either match counts. This is the ONE predicate the removal rule and the
 *   panel's usage count share (`G1`).
 *
 * @param visual   The visual to check.
 * @param material The entry's material object; may be null.
 * @param name     The entry's name; may be empty.
 * @return true when the visual draws with the entry.
 */
bool visualReferences(const vn::robotics::workcell::Visual& visual, const vn::models::Material* material, const vn::String& name)
{
    return (material != nullptr && visual.material().get() == material) || (!name.empty() && visual.materialName() == name);
}

/**
 * @brief The first link whose visuals reference a material library entry.
 *
 * @param data     The definition to search.
 * @param material The entry's material object; may be null.
 * @param name     The entry's name; may be empty.
 * @return The owning link, or null when no visual uses the entry.
 */
const vn::robotics::workcell::Link* firstVisualUser(const vn::robotics::workcell::DeviceData& data,
                                                    const vn::models::Material* material, const vn::String& name)
{
    for (const auto& link : data.links) {
        if (link == nullptr) {
            continue;
        }
        for (const vn::robotics::workcell::Visual& visual : link->visuals()) {
            if (visualReferences(visual, material, name)) {
                return link.get();
            }
        }
    }
    return nullptr;
}

/**
 * @brief Whether a colour is a finite RGBA value the material edit can store.
 *
 * @param color The colour to check.
 * @return true when every channel is finite and inside 0..1.
 */
bool isUnitColor(const vn::Colorf& color)
{
    const auto in_range = [](float channel) { return std::isfinite(channel) && channel >= 0.0f && channel <= 1.0f; };
    return in_range(color.r) && in_range(color.g) && in_range(color.b) && in_range(color.a);
}

/**
 * @brief Whether two metadata values state the same definition facts.
 *
 * @details
 * - Every field is compared, including the timestamps and the normalized length unit the caller did not edit: a
 *   metadata edit that changes one field must not answer "unchanged" because only the edited one was tested (`G1`).
 *
 * @param left  One value.
 * @param right The other value.
 * @return true when every field is equal.
 */
bool sameMetadata(const vn::robotics::workcell::DeviceMetadata& left,
                  const vn::robotics::workcell::DeviceMetadata& right)
{
    return left.id == right.id && left.name == right.name && left.description == right.description &&
           left.sn == right.sn && left.manufacturer == right.manufacturer && left.model == right.model &&
           left.author == right.author && left.version == right.version && left.create_time == right.create_time &&
           left.modified_time == right.modified_time && left.length_unit == right.length_unit &&
           left.ik_solver_type == right.ik_solver_type;
}

} // namespace

DefinitionEdit addLink(const vn::robotics::workcell::Device& device, const LinkSpec& spec)
{
    if (spec.name.empty()) {
        return refuse(vn::String(u8"a link needs a name"));
    }
    if (!isFinite(spec.offset)) {
        return refuse(vn::String(u8"the joint placement is not a finite point"));
    }
    if (spec.lower > spec.upper) {
        return refuse(vn::String(u8"the joint limits run backwards"));
    }
    if (spec.joint != LinkJoint::Fixed && !(spec.axis.length() > 0.0)) {
        return refuse(vn::String(u8"a movable joint needs a non-zero axis"));
    }

    const vn::robotics::workcell::DeviceData* const current = device.data();
    std::unique_ptr<vn::robotics::workcell::DeviceData> definition =
      current != nullptr ? current->clone() : std::make_unique<vn::robotics::workcell::DeviceData>();

    const auto link_named = [&definition](const vn::String& name) -> vn::robotics::workcell::Link* {
        for (const auto& link : definition->links) {
            if (link != nullptr && link->name() == name) {
                return link.get();
            }
        }
        return nullptr;
    };

    if (link_named(spec.name) != nullptr) {
        return refuse(vn::String(u8"a link named '") + spec.name + vn::String(u8"' already exists"));
    }

    auto link = std::make_unique<vn::robotics::workcell::Link>(spec.name);

    if (spec.parent.empty()) {
        // An empty parent names the base link, which only a definition without links can accept: anything else would
        // create a second root and fail Device::init()'s "multiple base links" check.
        if (!definition->links.empty()) {
            return refuse(vn::String(u8"a definition with links needs a parent link"));
        }
        definition->links.push_back(std::move(link));
        return { std::move(definition), true, {} };
    }

    vn::robotics::workcell::Link* const parent = link_named(spec.parent);
    if (parent == nullptr) {
        return refuse(vn::String(u8"no link named '") + spec.parent + vn::String(u8"' exists"));
    }

    const vn::String joint_name =
      !spec.joint_name.empty() ? spec.joint_name : vn::String(u8"joint_") + spec.name;
    for (const auto& joint : definition->joints) {
        if (joint != nullptr && joint->name() == joint_name) {
            return refuse(vn::String(u8"a joint named '") + joint_name + vn::String(u8"' already exists"));
        }
    }

    auto joint = std::make_unique<vn::robotics::workcell::Joint>(frameTypeOf(spec.joint));
    joint->setName(joint_name);

    vn::math::Isometry3d placement;
    placement.postTranslate(spec.offset);
    joint->setFixedTransform(placement);

    if (spec.joint != LinkJoint::Fixed) {
        vn::robotics::kinematics::DofInfo dof;
        dof.type  = dofTypeOf(spec.joint);
        dof.axis  = spec.axis.normalized();
        dof.lower = spec.lower;
        dof.upper = spec.upper;
        joint->setDofInfos({ dof });
    }

    joint->setParentLink(parent);
    joint->setChildLink(link.get());

    definition->links.push_back(std::move(link));
    definition->joints.push_back(std::move(joint));
    return { std::move(definition), true, {} };
}

/**
 * @brief One edit's private draft: a deep clone plus the name/relationship lookups every verb needs.
 *
 * @details
 * - This is the reference builder's `VBuilderBase` idea reduced to one edit: the live definition is never mutated,
 *   and every verb shares the same clone, the same link/joint lookup and the same base/child rules (`G1`, `G10`).
 * - `take()` and `unchanged()` both hand the draft over; the difference is the `changed` flag the caller uses to
 *   decide whether installing it makes sense.
 */
class Draft {
  public:
    /**
     * @brief Clones one device's definition, or starts an empty one for an uninitialised device.
     *
     * @param device The device whose definition is edited; borrowed.
     */
    explicit Draft(const vn::robotics::workcell::Device& device)
      : data_(device.data() != nullptr ? device.data()->clone()
                                       : std::make_unique<vn::robotics::workcell::DeviceData>())
    {}

  public:
    /// The definition being edited.
    vn::robotics::workcell::DeviceData& data() const
    {
        return *data_;
    }

    /**
     * @brief Finds one link by name.
     *
     * @param name The link name.
     * @return The link, or null when the definition has none by that name.
     */
    vn::robotics::workcell::Link* link(const vn::String& name) const
    {
        for (const auto& link : data_->links) {
            if (link != nullptr && link->name() == name) {
                return link.get();
            }
        }
        return nullptr;
    }

    /**
     * @brief Finds one joint by name.
     *
     * @param name The joint name.
     * @return The joint, or null when the definition has none by that name.
     */
    vn::robotics::workcell::Joint* joint(const vn::String& name) const
    {
        for (const auto& joint : data_->joints) {
            if (joint != nullptr && joint->name() == name) {
                return joint.get();
            }
        }
        return nullptr;
    }

    /**
     * @brief The joint that carries one link (the joint whose child it is).
     *
     * @param link The link.
     * @return The carrying joint, or null for the base link.
     */
    vn::robotics::workcell::Joint* carrier(const vn::robotics::workcell::Link& link) const
    {
        for (const auto& joint : data_->joints) {
            if (joint != nullptr && joint->childLink() == &link) {
                return joint.get();
            }
        }
        return nullptr;
    }

    /**
     * @brief Whether a link is the chain's root.
     *
     * @param link The link.
     * @return true when no joint carries it.
     */
    bool isBase(const vn::robotics::workcell::Link& link) const
    {
        return carrier(link) == nullptr;
    }

    /**
     * @brief Finds one material library entry by name.
     *
     * @param name The material name.
     * @return The entry, or null when the library has none by that name.
     */
    vn::robotics::workcell::DeviceMaterial* material(const vn::String& name) const
    {
        for (auto& entry : data_->materials) {
            if (entry.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }

    /**
     * @brief Moves every visual that referenced a material onto its replacement object.
     *
     * @details
     * - A library material is shared by pointer with the visuals that resolved it, so replacing an entry without this
     *   rebind would leave the installed definition drawing from the old object (`P11`). A visual that referenced the
     *   entry by name keeps its name and gets the new pointer; an inline visual keeps its empty name.
     *
     * @param previous      The old material object; may be null.
     * @param previous_name The old entry name; may be empty.
     * @param next          The replacement object.
     */
    void rebindMaterial(const vn::models::Material* previous, const vn::String& previous_name,
                        const vn::intrusive_ptr<vn::models::Material>& next)
    {
        for (auto& link : data_->links) {
            if (link == nullptr) {
                continue;
            }
            for (vn::robotics::workcell::Visual& visual : link->visuals()) {
                if (!visualReferences(visual, previous, previous_name)) {
                    continue;
                }
                const bool named = !previous_name.empty() && visual.materialName() == previous_name;
                visual.setMaterial(next);
                if (named) {
                    visual.setMaterialName(next->name());
                }
            }
        }
    }

    /**
     * @brief Whether any joint hangs a child link under this link.
     *
     * @param link The link.
     * @return true when the link is a parent of another link.
     */
    bool hasChildren(const vn::robotics::workcell::Link& link) const
    {
        for (const auto& joint : data_->joints) {
            if (joint != nullptr && joint->parentLink() == &link) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Whether a link is another or hangs below it in the definition's chain.
     *
     * @param candidate The link to test.
     * @param ancestor  The link that must be the candidate itself or above it.
     * @return true when `candidate` is `ancestor` or descends from it.
     */
    bool descendsFrom(const vn::robotics::workcell::Link& candidate, const vn::robotics::workcell::Link& ancestor) const
    {
        const vn::robotics::workcell::Link* current = &candidate;
        while (current != nullptr) {
            if (current == &ancestor) {
                return true;
            }
            const vn::robotics::workcell::Joint* const joint = carrier(*current);
            if (joint == nullptr) {
                return false; // the base link: nothing hangs above it
            }
            current = joint->parentLink();
        }
        return false;
    }

    /**
     * @brief Removes the joint that carries one link; an un-carried link is left alone.
     *
     * @param link The link being removed.
     */
    void eraseCarrier(const vn::robotics::workcell::Link& link)
    {
        auto& joints = data_->joints;
        joints.erase(std::remove_if(joints.begin(), joints.end(),
                                    [&link](const auto& joint) { return joint != nullptr && joint->childLink() == &link; }),
                     joints.end());
    }

    /**
     * @brief Removes one link from the definition.
     *
     * @param link The link being removed.
     */
    void eraseLink(const vn::robotics::workcell::Link& link)
    {
        auto& links = data_->links;
        links.erase(std::remove_if(links.begin(), links.end(), [&link](const auto& candidate) { return candidate.get() == &link; }),
                    links.end());
    }

    /// Hands the changed definition to the caller.
    DefinitionEdit take()
    {
        return { std::move(data_), true, {} };
    }

    /// Hands an unchanged definition to the caller, which must not install it.
    DefinitionEdit unchanged()
    {
        return { std::move(data_), false, {} };
    }

  private:
    std::unique_ptr<vn::robotics::workcell::DeviceData> data_;
};

/**
 * @brief Composes a joint's fixed transform from its offset and its extrinsic-XYZ rotation.
 *
 * @param spec The editable joint state.
 * @return The transform in the parent link's base frame.
 */
vn::math::Isometry3d poseOf(const JointSpec& spec)
{
    return detail::poseTransform(spec.offset, spec.rotation);
}


JointSpec jointSpec(const vn::robotics::workcell::Joint& joint)
{
    JointSpec spec;
    if (!joint.dofInfos().empty()) {
        const vn::robotics::kinematics::DofInfo& dof = joint.dofInfos().front();
        spec.axis               = dof.axis;
        spec.lower              = dof.lower;
        spec.upper              = dof.upper;
        spec.velocity_limit     = dof.velocity_limit;
        spec.acceleration_limit = dof.acceleration_limit;
    }
    const vn::math::Isometry3d pose = joint.fixedTransform();
    spec.offset   = { pose.translation.x, pose.translation.y, pose.translation.z };
    spec.rotation = detail::rotationOfPose(pose);
    return spec;
}

DefinitionEdit setJoint(const vn::robotics::workcell::Device& device, const vn::String& joint_name, const JointSpec& spec)
{
    if (!isFinite(spec.axis) || !isFinite(spec.offset) || !isFinite(spec.rotation) || !isFinite(spec.lower) || !isFinite(spec.upper) ||
        !isFinite(spec.velocity_limit) || !isFinite(spec.acceleration_limit)) {
        return refuse(vn::String(u8"the joint state is not a finite value"));
    }

    Draft draft(device);
    vn::robotics::workcell::Joint* const joint = draft.joint(joint_name);
    if (joint == nullptr) {
        return refuse(vn::String(u8"no joint named '") + joint_name + vn::String(u8"' exists"));
    }
    if (joint->dofInfos().size() > 1) {
        return refuse(vn::String(u8"joint '") + joint_name + vn::String(u8"' has more than one degree of freedom"));
    }

    // A fixed joint keeps its (empty) degree-of-freedom list; only a movable one states an axis and limits.
    std::vector<vn::robotics::kinematics::DofInfo> dofs = joint->dofInfos();
    if (dofs.size() == 1) {
        if (!(spec.axis.length() > 0.0)) {
            return refuse(vn::String(u8"a movable joint needs a non-zero axis"));
        }
        // An interval stated backwards is the SAME interval: the pair is ordered here, because the model reads
        // `lower >= upper` as "unbounded" (`DofInfo::isBounded`), and storing an inverted pair would silently turn the
        // travel range the user stated into none. Ordering it is the one rule, so no surface has to pre-sort the fields.
        dofs.front().axis  = spec.axis.normalized();
        dofs.front().lower = std::min(spec.lower, spec.upper);
        dofs.front().upper = std::max(spec.lower, spec.upper);
        dofs.front().velocity_limit     = spec.velocity_limit;
        dofs.front().acceleration_limit = spec.acceleration_limit;
    }

    const vn::math::Isometry3d current_pose = joint->fixedTransform();
    const vn::math::Isometry3d new_pose      = poseOf(spec);

    bool changed = !detail::samePose(current_pose, new_pose);
    if (dofs.size() == 1) {
        const vn::robotics::kinematics::DofInfo& old = joint->dofInfos().front();
        changed = changed || !old.axis.isEqual(dofs.front().axis, detail::kPoseEpsilon) ||
                  old.lower != dofs.front().lower || old.upper != dofs.front().upper ||
                  old.velocity_limit != dofs.front().velocity_limit ||
                  old.acceleration_limit != dofs.front().acceleration_limit;
    }
    if (!changed) {
        return draft.unchanged();
    }

    joint->setFixedTransform(new_pose);
    if (!dofs.empty()) {
        joint->setDofInfos(dofs);
    }
    return draft.take();
}

DefinitionEdit renameLink(const vn::robotics::workcell::Device& device, const vn::String& link_name, const vn::String& new_name)
{
    if (new_name.empty()) {
        return refuse(vn::String(u8"a link needs a name"));
    }

    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }
    if (link->name() == new_name) {
        return draft.unchanged();
    }
    if (draft.link(new_name) != nullptr) {
        return refuse(vn::String(u8"a link named '") + new_name + vn::String(u8"' already exists"));
    }

    link->setName(new_name);
    return draft.take();
}

DefinitionEdit removeLink(const vn::robotics::workcell::Device& device, const vn::String& link_name)
{
    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }
    if (draft.isBase(*link)) {
        return refuse(vn::String(u8"the base link is the root of the device and cannot be removed"));
    }
    if (draft.hasChildren(*link)) {
        return refuse(vn::String(u8"link '") + link_name + vn::String(u8"' has child links; remove them first"));
    }

    draft.eraseCarrier(*link);
    draft.eraseLink(*link);
    return draft.take();
}

DefinitionEdit setLinkParent(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                             const vn::String& parent_name)
{
    if (parent_name.empty()) {
        return refuse(vn::String(u8"a link needs a parent link"));
    }

    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }

    vn::robotics::workcell::Joint* const carrier = draft.carrier(*link);
    if (carrier == nullptr) {
        return refuse(vn::String(u8"link '") + link_name + vn::String(u8"' is the base link and has no parent to change"));
    }

    vn::robotics::workcell::Link* const parent = draft.link(parent_name);
    if (parent == nullptr) {
        return refuse(vn::String(u8"no link named '") + parent_name + vn::String(u8"' exists"));
    }
    if (carrier->parentLink() == parent) {
        return draft.unchanged();
    }
    if (draft.descendsFrom(*parent, *link)) {
        return refuse(vn::String(u8"link '") + link_name + vn::String(u8"' cannot hang from '") + parent_name +
                      vn::String(u8"': the chain would close a cycle"));
    }

    carrier->setParentLink(parent);
    return draft.take();
}

DefinitionEdit setMetadata(const vn::robotics::workcell::Device& device,
                           const vn::robotics::workcell::DeviceMetadata& metadata)
{
    Draft draft(device);
    vn::robotics::workcell::DeviceData& data = draft.data();
    if (sameMetadata(data.metadata, metadata)) {
        return draft.unchanged();
    }

    data.metadata = metadata;
    return draft.take();
}

DefinitionEdit setAdditionalParameters(const vn::robotics::workcell::Device& device,
                                       const vn::robotics::workcell::DeviceData::AdditionalParameters& parameters)
{
    // The file format writes a parameter as `<string name="..."/>`, so an unnamed one cannot be represented; every
    // value is stored verbatim.
    for (const auto& entry : parameters) {
        if (entry.first.empty()) {
            return refuse(vn::String(u8"a parameter needs a key"));
        }
    }

    Draft draft(device);
    vn::robotics::workcell::DeviceData& data = draft.data();
    if (data.additional_parameters == parameters) {
        return draft.unchanged();
    }

    data.additional_parameters = parameters;
    return draft.take();
}

DefinitionEdit addMaterial(const vn::robotics::workcell::Device& device, const MaterialSpec& spec)
{
    if (spec.name.empty()) {
        return refuse(vn::String(u8"a material needs a name"));
    }
    if (!isUnitColor(spec.color)) {
        return refuse(vn::String(u8"the colour is not an RGBA value in 0..1"));
    }

    Draft draft(device);
    if (draft.material(spec.name) != nullptr) {
        return refuse(vn::String(u8"a material named '") + spec.name + vn::String(u8"' already exists"));
    }

    auto material = vn::make_intrusive<vn::models::ColorMaterial>(spec.color);
    material->setName(spec.name);
    draft.data().materials.push_back(vn::robotics::workcell::DeviceMaterial{ spec.name, material });
    return draft.take();
}

DefinitionEdit removeMaterial(const vn::robotics::workcell::Device& device, const vn::String& name)
{
    Draft draft(device);
    vn::robotics::workcell::DeviceMaterial* const entry = draft.material(name);
    if (entry == nullptr) {
        return refuse(vn::String(u8"no material named '") + name + vn::String(u8"' exists"));
    }
    if (const vn::robotics::workcell::Link* const user = firstVisualUser(draft.data(), entry->material.get(), entry->name);
        user != nullptr) {
        return refuse(vn::String(u8"material '") + name + vn::String(u8"' is used by link '") + user->name() +
                      vn::String(u8"' and cannot be removed"));
    }

    auto& materials = draft.data().materials;
    materials.erase(std::remove_if(materials.begin(), materials.end(), [&name](const auto& candidate) { return candidate.name == name; }),
                    materials.end());
    return draft.take();
}

DefinitionEdit setMaterialColor(const vn::robotics::workcell::Device& device, const vn::String& name, const vn::Colorf& color)
{
    if (!isUnitColor(color)) {
        return refuse(vn::String(u8"the colour is not an RGBA value in 0..1"));
    }

    Draft draft(device);
    vn::robotics::workcell::DeviceMaterial* const entry = draft.material(name);
    if (entry == nullptr) {
        return refuse(vn::String(u8"no material named '") + name + vn::String(u8"' exists"));
    }
    const auto* const current = dynamic_cast<const vn::models::ColorMaterial*>(entry->material.get());
    if (current == nullptr) {
        return refuse(vn::String(u8"material '") + name + vn::String(u8"' is not a colour material"));
    }
    // The panel and the reference builder state 8-bit channels, so "the same colour" is decided at that precision: a
    // float-exact compare would dirty the document when a user opens a row whose package colour is a float and presses
    // Apply without changing anything (the field quantizes it on the way in).
    const vn::Color before = current->color().toColor();
    const vn::Color after  = color.toColor();
    if (before.r == after.r && before.g == after.g && before.b == after.b && before.a == after.a) {
        return draft.unchanged();
    }

    // The live definition shares the material object with its visuals, so the edit copies it and rebinds every user; a
    // mutation in place would change the live device without a commit and leave the two definitions aliasing one object.
    const vn::intrusive_ptr<vn::models::Material> previous = entry->material;
    auto                                          next     = vn::make_intrusive<vn::models::ColorMaterial>(color);
    next->setName(name);
    entry->material = next;
    draft.rebindMaterial(previous.get(), name, next);
    return draft.take();
}

std::size_t materialUseCount(const vn::robotics::workcell::Device& device, const vn::String& name)
{
    const vn::robotics::workcell::DeviceData* const data = device.data();
    if (data == nullptr) {
        return 0;
    }
    const vn::models::Material* material = nullptr;
    for (const vn::robotics::workcell::DeviceMaterial& entry : data->materials) {
        if (entry.name == name) {
            material = entry.material.get();
            break;
        }
    }

    std::size_t count = 0;
    for (const auto& link : data->links) {
        if (link == nullptr) {
            continue;
        }
        for (const vn::robotics::workcell::Visual& visual : link->visuals()) {
            if (visualReferences(visual, material, name)) {
                ++count;
            }
        }
    }
    return count;
}

DefinitionEdit assignVisualMaterial(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                                    std::size_t visual_index, const vn::String& material_name)
{
    if (material_name.empty()) {
        return refuse(vn::String(u8"a visual material needs a library entry"));
    }

    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }

    std::vector<vn::robotics::workcell::Visual>& visuals = link->visuals();
    if (visual_index >= visuals.size()) {
        return refuse(vn::String(u8"link '") + link_name + vn::String(u8"' has no visual at index ") +
                      vn::String::number(static_cast<long long>(visual_index)));
    }

    vn::robotics::workcell::DeviceMaterial* const entry = draft.material(material_name);
    if (entry == nullptr) {
        return refuse(vn::String(u8"no material named '") + material_name + vn::String(u8"' exists"));
    }
    if (entry->material == nullptr) {
        return refuse(vn::String(u8"material '") + material_name + vn::String(u8"' carries no material object"));
    }

    vn::robotics::workcell::Visual& visual = visuals[visual_index];
    // Settled means BOTH halves name this entry: the name a package round-trips and the object a draw uses. A visual
    // that carries only one of them is repaired rather than answered as unchanged, because the next save or the next
    // rebuild would otherwise disagree with the other half (`G4`).
    if (visual.materialName() == entry->name && visual.material().get() == entry->material.get()) {
        return draft.unchanged();
    }

    visual.setMaterialName(entry->name);
    visual.setMaterial(entry->material);
    return draft.take();
}

DefinitionEdit addLinkCollision(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                                const vn::intrusive_ptr<vn::models::Shape>& shape,
                                const GeometryPlacement& placement)
{
    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }

    // The body rule is the kit's one (`addCollisionBody`): this function only decides which DEFINITION the edited body
    // is installed through.
    if (vn::String reason = addCollisionBody(*link, shape, placement); !reason.empty()) {
        return refuse(std::move(reason));
    }
    return draft.take();
}

DefinitionEdit addLinkVisual(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                             const vn::intrusive_ptr<vn::models::Shape>& shape, const GeometryPlacement& placement)
{
    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }

    if (vn::String reason = addVisualBody(*link, shape, placement); !reason.empty()) {
        return refuse(std::move(reason));
    }
    return draft.take();
}

DefinitionEdit removeLinkCollision(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                                   std::size_t collision_index)
{
    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }

    if (vn::String reason = removeCollisionBody(*link, collision_index); !reason.empty()) {
        return refuse(vn::String(u8"link '") + link_name + vn::String(u8"' ") + std::move(reason));
    }
    return draft.take();
}

DefinitionEdit removeLinkVisual(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                                std::size_t visual_index)
{
    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }

    if (vn::String reason = removeVisualBody(*link, visual_index); !reason.empty()) {
        return refuse(vn::String(u8"link '") + link_name + vn::String(u8"' ") + std::move(reason));
    }
    return draft.take();
}

DefinitionEdit setLinkCollision(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                                std::size_t collision_index, const vn::intrusive_ptr<vn::models::Shape>& shape,
                                const GeometryPlacement& placement)
{
    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }

    std::vector<vn::robotics::workcell::Collision>& collisions = link->collisions();
    if (collision_index >= collisions.size()) {
        return refuse(vn::String(u8"link '") + link_name + vn::String(u8"' has no collision at index ") +
                      vn::String::number(static_cast<long long>(collision_index)));
    }

    // The stored geometry is compared with the stated one BEFORE the body rule runs, because "the same numbers again"
    // is a no-op the caller must not install (`G4`).
    const vn::intrusive_ptr<vn::models::Shape>& current = collisions[collision_index].shape();
    if (shape != nullptr && current != nullptr &&
        detail::statesSameGeometry(*current, collisions[collision_index].tf(), *shape, placement)) {
        return draft.unchanged();
    }

    if (vn::String reason = setCollisionBody(*link, collision_index, shape, placement); !reason.empty()) {
        return refuse(std::move(reason));
    }
    return draft.take();
}

DefinitionEdit setLinkVisual(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                             std::size_t visual_index, const vn::intrusive_ptr<vn::models::Shape>& shape,
                             const GeometryPlacement& placement)
{
    Draft draft(device);
    vn::robotics::workcell::Link* const link = draft.link(link_name);
    if (link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }

    std::vector<vn::robotics::workcell::Visual>& visuals = link->visuals();
    if (visual_index >= visuals.size()) {
        return refuse(vn::String(u8"link '") + link_name + vn::String(u8"' has no visual at index ") +
                      vn::String::number(static_cast<long long>(visual_index)));
    }

    const vn::intrusive_ptr<vn::models::Shape>& current = visuals[visual_index].shape();
    if (shape != nullptr && current != nullptr &&
        detail::statesSameGeometry(*current, visuals[visual_index].tf(), *shape, placement)) {
        return draft.unchanged();
    }

    if (vn::String reason = setVisualBody(*link, visual_index, shape, placement); !reason.empty()) {
        return refuse(std::move(reason));
    }
    return draft.take();
}

} // namespace robotstudio::kit
