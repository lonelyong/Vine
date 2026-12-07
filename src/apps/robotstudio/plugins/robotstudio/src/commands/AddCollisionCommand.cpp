#include "AddCollisionCommand.hpp"

#include <optional>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Point3.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "CollisionSupport.hpp"
#include "RoboticsDocumentTypes.hpp"

namespace robotstudio
{

namespace
{

/// The primitive a `shape` choice names; an unknown word is the box, the choice set's default.
robotstudio::kit::CollisionShape collisionShapeFrom(const vn::String& choice)
{
    if (choice == vn::String(u8"cylinder")) {
        return robotstudio::kit::CollisionShape::Cylinder;
    }
    if (choice == vn::String(u8"sphere")) {
        return robotstudio::kit::CollisionShape::Sphere;
    }
    return robotstudio::kit::CollisionShape::Box;
}

} // namespace

VN_OBJECT_META_IMPL(AddCollisionCommand, vn::appfw::Command)

vn::String AddCollisionCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Link");
}

vn::String AddCollisionCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Add a collision body to a link or a rigid object");
}

vn::appfw::CommandRequirements AddCollisionCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    // BOTH DOCUMENT TYPES: the family decides what the owner means, so the command declares the product's one type list
    // instead of picking a type (2.27, 2.33).
    for (const char8_t* type_id : kRoboticsDocumentTypeIds) {
        requirements.document_types.emplace_back(type_id);
    }
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AddCollisionCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter shape;
    shape.name          = u8"shape";
    shape.kind          = CommandParameterKind::Choice;
    shape.default_value = CommandValue(u8"box");
    shape.description   = vn::appfw::translate(u8"robotstudio", u8"Primitive the collision body is made of");
    shape.choices       = { vn::String(u8"box"), vn::String(u8"cylinder"), vn::String(u8"sphere") };

    // One vector for three primitives, because that is how the model stores them: the shape reads the components it
    // needs, and the sentence names which is which.
    CommandParameter size;
    size.name        = u8"size";
    size.kind        = CommandParameterKind::Point3d;
    size.position    = 0;
    size.required    = true;
    size.description = vn::appfw::translate(
      u8"robotstudio", u8"Shape size in millimetres: box width/height/depth, cylinder radius/height, sphere radius");

    CommandParameter offset;
    offset.name        = u8"offset";
    offset.kind        = CommandParameterKind::Point3d;
    offset.description = vn::appfw::translate(u8"robotstudio", u8"Placement in the owner's base frame (mm)");

    CommandParameter rotation;
    rotation.name        = u8"rotation";
    rotation.kind        = CommandParameterKind::Point3d;
    rotation.description = vn::appfw::translate(u8"robotstudio", u8"Orientation in the owner's base frame (degrees, XYZ)");

    // The owner is optional because the picture's selection already names it; an explicit name wins so a script can
    // address a body without touching the view.
    CommandParameter owner;
    owner.name        = u8"owner";
    owner.kind        = CommandParameterKind::String;
    owner.description = vn::appfw::translate(
      u8"robotstudio", u8"Link (a device) or scene object (a scene) that receives the body; empty uses the selection");

    set.parameters = { size, shape, offset, rotation, owner };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> AddCollisionCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    RoboticsDocument* document = detail::roboticsDocumentOf(context);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a robot document"));
    }

    const std::optional<vn::math::Point3d> size = context->arguments().value<vn::math::Point3d>(u8"size");
    if (!size.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"add_collision needs a size"));
    }

    const std::optional<vn::String> owner =
      detail::collisionOwnerOf(context, *document, context->arguments().value<vn::String>(u8"owner"));
    if (!owner.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a link or a rigid object to add a collision body to"));
    }

    robotstudio::kit::CollisionSpec spec;
    if (const std::optional<vn::String> shape = context->arguments().value<vn::String>(u8"shape"); shape.has_value()) {
        spec.shape = collisionShapeFrom(*shape);
    }
    spec.size = { size->x, size->y, size->z };
    if (const std::optional<vn::math::Point3d> offset = context->arguments().value<vn::math::Point3d>(u8"offset");
        offset.has_value()) {
        spec.offset = { offset->x, offset->y, offset->z };
    }
    if (const std::optional<vn::math::Point3d> rotation = context->arguments().value<vn::math::Point3d>(u8"rotation");
        rotation.has_value()) {
        spec.rotation = { rotation->x, rotation->y, rotation->z };
    }

    co_return detail::collisionEditResult(document->addCollision(*owner, spec));
}

} // namespace robotstudio
