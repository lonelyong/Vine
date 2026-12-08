#include "GeometrySupport.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Point3.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "EditSupport.hpp"
#include "RoboticsDocument.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio::detail
{

RoboticsDocument* roboticsDocumentOf(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<RoboticsDocument*>(context->target().document) : nullptr;
}

std::optional<vn::String> geometryOwnerOf(vn::appfw::CommandExecutionContext* context,
                                          const RoboticsDocument& document,
                                          const std::optional<vn::String>& argument)
{
    if (argument.has_value() && !argument->empty()) {
        return *argument;
    }

    auto* view = context != nullptr ? dynamic_cast<SceneRenderView*>(context->target().view) : nullptr;
    if (view == nullptr) {
        return std::nullopt;
    }

    if (const vn::raw_ptr<const vn::robotics::workcell::Device> device = document.definitionDevice();
        device != nullptr) {
        const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
        if (links.empty()) {
            return std::nullopt;
        }
        if (view->selectedObject() == device && view->selectedLink() < links.size() &&
            links[view->selectedLink()] != nullptr) {
            return links[view->selectedLink()]->name();
        }
        return device->baseLink() != nullptr ? std::optional<vn::String>(device->baseLink()->name()) : std::nullopt;
    }

    const vn::raw_ptr<vn::robotics::workcell::Workcell>           cell = document.workcell();
    const vn::raw_ptr<const vn::robotics::workcell::SceneObject> selected =
      cell != nullptr ? view->selectedObject() : nullptr;
    if (selected == nullptr) {
        return std::nullopt;
    }
    // ANY selected object of this workcell is the owner; whether it can carry a body is the EDIT's answer, with the
    // sentence that says what a device's bodies are instead of a silent "nothing selected" (`G4`).
    for (const vn::raw_ptr<vn::robotics::workcell::SceneObject> object : cell->objects()) {
        if (object == selected) {
            return object->name();
        }
    }
    return std::nullopt;
}

std::vector<vn::appfw::CommandParameterSet> geometryParameterSets(const vn::String& description)
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description;

    // The kit's table is the one vocabulary: the choice list, its default and the builder all read it, so a kind added
    // there is offered here without a second spelling (`G1`, `G6`).
    CommandParameter shape;
    shape.name        = u8"shape";
    shape.kind        = CommandParameterKind::Choice;
    shape.description = vn::appfw::translate(u8"robotstudio", u8"Geometry kind: a primitive or a mesh file");
    for (const robotstudio::kit::GeometryTypeInfo& row : robotstudio::kit::geometryTypes()) {
        shape.choices.push_back(row.token);
    }
    if (!shape.choices.empty()) {
        shape.default_value = CommandValue(shape.choices.front());
    }

    // A primitive reads `size`; a mesh reads `input`. Both are optional in the declaration because which one is
    // required depends on `shape`, and the body answers `InvalidArguments` for the missing one (`G4`).
    CommandParameter size;
    size.name        = u8"size";
    size.kind        = CommandParameterKind::Point3d;
    size.description = vn::appfw::translate(
      u8"robotstudio", u8"Shape size in millimetres: box width/height/depth, cylinder radius/height, sphere radius");

    CommandParameter input;
    input.name        = u8"input";
    input.kind        = CommandParameterKind::File;
    input.description = vn::appfw::translate(u8"robotstudio", u8"Mesh file the geometry is read from");
    for (const robotstudio::kit::GeometryTypeInfo& row : robotstudio::kit::geometryTypes()) {
        for (const vn::String& extension : row.file_extensions) {
            if (std::find(input.extensions.begin(), input.extensions.end(), extension) == input.extensions.end()) {
                input.extensions.push_back(extension);
            }
        }
    }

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
      u8"robotstudio", u8"Link (a device) or scene object (a scene) that receives the geometry; empty uses the selection");

    set.parameters = { shape, size, input, offset, rotation, owner };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> addGeometryFromArguments(vn::appfw::CommandExecutionContext* context,
                                                                   bool visual)
{
    RoboticsDocument* document = roboticsDocumentOf(context);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a robot document"));
    }

    const std::optional<vn::String> owner =
      geometryOwnerOf(context, *document, context->arguments().value<vn::String>(u8"owner"));
    if (!owner.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a link or a rigid object to add geometry to"));
    }

    const std::optional<vn::String> token = context->arguments().value<vn::String>(u8"shape");
    const robotstudio::kit::GeometryTypeInfo* const row =
      token.has_value() ? robotstudio::kit::geometryTypeFromToken(*token) : nullptr;
    if (row == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"The call needs a geometry kind"));
    }

    robotstudio::kit::GeometrySource source;
    source.type = row->type;

    robotstudio::kit::GeometryPlacement placement;
    if (const std::optional<vn::math::Point3d> offset = context->arguments().value<vn::math::Point3d>(u8"offset");
        offset.has_value()) {
        placement.offset_mm = { offset->x, offset->y, offset->z };
    }
    if (const std::optional<vn::math::Point3d> rotation = context->arguments().value<vn::math::Point3d>(u8"rotation");
        rotation.has_value()) {
        placement.rotation_deg = { rotation->x, rotation->y, rotation->z };
    }

    robotstudio::kit::ShapeBuild built;
    if (row->file_extensions.empty()) {
        const std::optional<vn::math::Point3d> size = context->arguments().value<vn::math::Point3d>(u8"size");
        if (!size.has_value()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                               vn::appfw::translate(u8"robotstudio", u8"A primitive geometry needs a size"));
        }
        source.size_mm = { size->x, size->y, size->z };
        built          = robotstudio::kit::buildShape(source);
        if (!built) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments, built.reason);
        }
    }
    else {
        const std::optional<vn::String> input = context->arguments().value<vn::String>(u8"input");
        if (!input.has_value() || input->empty()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                               vn::appfw::translate(u8"robotstudio", u8"A mesh geometry needs a mesh file"));
        }
        source.file = *input;

        vn::appfw::OperationProgress progress = context->progress();
        const vn::String             label    = vn::appfw::translate(u8"robotstudio", u8"Reading the mesh");
        auto                         root     = vn::appfw::beginOperationProgress(progress, label);
        auto                         stage    = vn::appfw::workerStage(root);
        try {
            built = co_await vn::appfw::runOnWorker(
              progress, std::move(stage), label,
              [source](vn::progress::ProgressRange read_progress) {
                  return robotstudio::kit::buildShape(source, std::move(read_progress));
              });
        }
        catch (const std::exception& e) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
        }
        catch (...) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                               vn::appfw::translate(u8"robotstudio", u8"The mesh file could not be read"));
        }

        co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();
        if (context->isCancelled()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
        }
        if (!built) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, built.reason);
        }
    }

    co_return commandResultOf(visual ? document->addVisual(*owner, built.shape, placement)
                                     : document->addCollision(*owner, built.shape, placement));
}

} // namespace robotstudio::detail
