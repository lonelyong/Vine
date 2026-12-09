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
#include <vine/intrusive_ptr.hpp>
#include <vine/math/Point3.hpp>
#include <vine/models/Shape.hpp>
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

namespace
{

/**
 * @brief The six parameters that state one geometry, in the order every geometry command declares them.
 *
 * @details
 * - THE CREATE PAIR AND THE EDIT PAIR READ ONE LIST: `add_collision` / `add_visual` state exactly these, and
 *   `set_collision` / `set_visual` state them after the index they address, so a caller that learned one grammar knows
 *   the other (`G1`, `G6`).
 *
 * @return The parameters: shape / size / input / offset / rotation / owner.
 */
std::vector<vn::appfw::CommandParameter> geometryParameters()
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandValue;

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
    owner.name         = u8"owner";
    owner.kind         = CommandParameterKind::String;
    owner.names_object = true;
    owner.description  = vn::appfw::translate(
      u8"robotstudio", u8"Link (a device) or scene object (a scene) that receives the geometry; empty uses the selection");

    return { shape, size, input, offset, rotation, owner };
}

} // namespace

std::vector<vn::appfw::CommandParameterSet> geometryParameterSets(const vn::String& description)
{
    vn::appfw::CommandParameterSet set;
    set.is_default  = true;
    set.description = description;
    set.parameters  = geometryParameters();
    return { set };
}

std::vector<vn::appfw::CommandParameterSet> geometryEditParameterSets(const vn::String& description,
                                                                     const vn::String& index_name,
                                                                     const vn::String& index_description)
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;

    CommandParameter index;
    index.name        = index_name;
    index.kind        = CommandParameterKind::Integer;
    index.position    = 0;
    index.required    = true;
    index.description = index_description;

    std::vector<CommandParameter> parameters;
    parameters.push_back(std::move(index));
    for (CommandParameter& parameter : geometryParameters()) {
        parameters.push_back(std::move(parameter));
    }

    vn::appfw::CommandParameterSet set;
    set.is_default  = true;
    set.description = description;
    set.parameters  = std::move(parameters);
    return { set };
}

namespace
{

/**
 * @brief What one geometry argument set states, once the call has been read.
 *
 * @details
 * - Exactly one half is set: the built geometry, or the refusal that stopped the call. The refusal IS the command's
 *   answer, so a caller forwards it instead of re-reading a status.
 */
struct GeometryRequest {
    /// The built shape; null when the call was refused.
    vn::intrusive_ptr<vn::models::Shape> shape;
    /// Where it sits in the owner's base frame.
    robotstudio::kit::GeometryPlacement placement;
    /// Set when the call cannot proceed.
    std::optional<vn::appfw::CommandResult> refusal;
};

/**
 * @brief The document and the owner one geometry command acts on, or the refusal that stopped it.
 */
struct GeometryTarget {
    /// The robot document being edited; null when the refusal is set.
    RoboticsDocument* document{ nullptr };
    /// The rigid body's owner, in this document's vocabulary.
    vn::String owner;
    /// Set when the call cannot proceed.
    std::optional<vn::appfw::CommandResult> refusal;
};

/**
 * @brief Resolves which document and which owner a geometry command addresses.
 *
 * @details
 * - ONE PRELUDE FOR FOUR COMMANDS: a target that is not a robot document and a call that names no owner while no rigid
 *   body is selected are the two ways a geometry command cannot start, so the four verbs answer them once here
 *   (`G1`, `G6`).
 * - The no-owner sentence is the caller's, because each verb says what it was about to do (`G4`).
 *
 * @param context  The execution context; may be null.
 * @param no_owner The translated sentence a call without an owner answers.
 * @return The target, or the refusal that stopped it.
 */
GeometryTarget geometryTargetOf(vn::appfw::CommandExecutionContext* context, const vn::String& no_owner)
{
    GeometryTarget target;
    target.document = roboticsDocumentOf(context);
    if (target.document == nullptr) {
        target.refusal = vn::appfw::CommandResult(
          vn::appfw::CommandStatus::NotApplicable,
          vn::appfw::translate(u8"robotstudio", u8"The current document is not a robot document"));
        return target;
    }

    std::optional<vn::String> owner =
      geometryOwnerOf(context, *target.document, context->arguments().value<vn::String>(u8"owner"));
    if (!owner.has_value()) {
        target.refusal = vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, no_owner);
        return target;
    }
    target.owner = std::move(*owner);
    return target;
}

/**
 * @brief Builds the geometry one call states, hopping to a worker when the row reads a file.
 *
 * @details
 * - THE READ HALF OF BOTH PAIRS: `shape` / `size` / `input` / `offset` / `rotation` mean the same thing to the create
 *   pair and the edit pair, so the parse, the worker hop, the cancellation check and the failure sentences are one
 *   implementation (`G1`, `G6`).
 * - A missing size or file is `InvalidArguments` (the call does not state what the row reads); a read failure is
 *   `Failed` with the kit's sentence; a cancelled call is `Cancelled`.
 * - It reads no body and installs nothing: the caller decides which document verb the built geometry goes to.
 *
 * @param context The execution context; may be null.
 * @return The built geometry, or the refusal that stopped the call.
 */
vn::async::Task<GeometryRequest> readGeometry(vn::appfw::CommandExecutionContext* context)
{
    const auto refuse = [](vn::appfw::CommandStatus status, vn::String sentence) {
        GeometryRequest refused;
        refused.refusal = vn::appfw::CommandResult(status, std::move(sentence));
        return refused;
    };

    const std::optional<vn::String> token = context->arguments().value<vn::String>(u8"shape");
    const robotstudio::kit::GeometryTypeInfo* const row =
      token.has_value() ? robotstudio::kit::geometryTypeFromToken(*token) : nullptr;
    if (row == nullptr) {
        co_return refuse(vn::appfw::CommandStatus::InvalidArguments,
                         vn::appfw::translate(u8"robotstudio", u8"The call needs a geometry kind"));
    }

    GeometryRequest request;
    robotstudio::kit::GeometrySource source;
    source.type = row->type;

    if (const std::optional<vn::math::Point3d> offset = context->arguments().value<vn::math::Point3d>(u8"offset");
        offset.has_value()) {
        request.placement.offset_mm = { offset->x, offset->y, offset->z };
    }
    if (const std::optional<vn::math::Point3d> rotation = context->arguments().value<vn::math::Point3d>(u8"rotation");
        rotation.has_value()) {
        request.placement.rotation_deg = { rotation->x, rotation->y, rotation->z };
    }

    robotstudio::kit::ShapeBuild built;
    if (row->file_extensions.empty()) {
        const std::optional<vn::math::Point3d> size = context->arguments().value<vn::math::Point3d>(u8"size");
        if (!size.has_value()) {
            co_return refuse(vn::appfw::CommandStatus::InvalidArguments,
                             vn::appfw::translate(u8"robotstudio", u8"A primitive geometry needs a size"));
        }
        source.size_mm = { size->x, size->y, size->z };
        built          = robotstudio::kit::buildShape(source);
        if (!built) {
            co_return refuse(vn::appfw::CommandStatus::InvalidArguments, built.reason);
        }
    }
    else {
        const std::optional<vn::String> input = context->arguments().value<vn::String>(u8"input");
        if (!input.has_value() || input->empty()) {
            co_return refuse(vn::appfw::CommandStatus::InvalidArguments,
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
            co_return refuse(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
        }
        catch (...) {
            co_return refuse(vn::appfw::CommandStatus::Failed,
                             vn::appfw::translate(u8"robotstudio", u8"The mesh file could not be read"));
        }

        co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();
        if (context->isCancelled()) {
            co_return refuse(vn::appfw::CommandStatus::Cancelled, {});
        }
        if (!built) {
            co_return refuse(vn::appfw::CommandStatus::Failed, built.reason);
        }
    }

    request.shape = built.shape;
    co_return request;
}

} // namespace

vn::async::Task<vn::appfw::CommandResult> addGeometryFromArguments(vn::appfw::CommandExecutionContext* context,
                                                                   bool visual)
{
    const GeometryTarget target = geometryTargetOf(
      context, vn::appfw::translate(u8"robotstudio", u8"Select a link or a rigid object to add geometry to"));
    if (target.refusal.has_value()) {
        co_return *target.refusal;
    }

    const GeometryRequest request = co_await readGeometry(context);
    if (request.refusal.has_value()) {
        co_return *request.refusal;
    }

    co_return commandResultOf(visual ? target.document->addVisual(target.owner, request.shape, request.placement)
                                     : target.document->addCollision(target.owner, request.shape, request.placement));
}

vn::async::Task<vn::appfw::CommandResult> setGeometryFromArguments(vn::appfw::CommandExecutionContext* context,
                                                                   bool visual)
{
    const GeometryTarget target = geometryTargetOf(
      context, vn::appfw::translate(u8"robotstudio", u8"Select a link or a rigid object whose geometry is replaced"));
    if (target.refusal.has_value()) {
        co_return *target.refusal;
    }

    const std::optional<int> index = context->arguments().value<int>(visual ? u8"visual" : u8"collision");
    if (!index.has_value() || *index < 0) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"The call needs the geometry's index"));
    }

    const GeometryRequest request = co_await readGeometry(context);
    if (request.refusal.has_value()) {
        co_return *request.refusal;
    }

    const std::size_t position = static_cast<std::size_t>(*index);
    co_return commandResultOf(
      visual ? target.document->setVisual(target.owner, position, request.shape, request.placement)
             : target.document->setCollision(target.owner, position, request.shape, request.placement));
}

} // namespace robotstudio::detail
