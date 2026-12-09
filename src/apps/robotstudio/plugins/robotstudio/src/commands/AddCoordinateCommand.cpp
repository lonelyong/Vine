#include "AddCoordinateCommand.hpp"

#include <optional>
#include <utility>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "EditSupport.hpp"
#include "SceneEditSupport.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(AddCoordinateCommand, vn::appfw::Command)

vn::String AddCoordinateCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Scene");
}

vn::String AddCoordinateCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Create a coordinate (a reference frame) in the scene");
}

vn::appfw::CommandRequirements AddCoordinateCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(WorkcellDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> AddCoordinateCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter name;
    name.name        = u8"name";
    name.kind        = CommandParameterKind::String;
    name.position    = 0;
    name.required    = true;
    name.label       = vn::appfw::translate(u8"robotstudio", u8"Name");
    name.description = vn::appfw::translate(u8"robotstudio", u8"Name of the coordinate; it is the object's identity");

    CommandParameter parent;
    parent.name         = u8"parent";
    parent.kind         = CommandParameterKind::String;
    parent.names_object = true;
    parent.label        = vn::appfw::translate(u8"robotstudio", u8"Parent");
    parent.description  = vn::appfw::translate(u8"robotstudio", u8"Object to mount on; empty mounts on the world frame");

    set.parameters = { name, parent };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> AddCoordinateCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    WorkcellDocument* document = detail::sceneDocumentOf(context);
    if (document == nullptr || document->workcell() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a scene"));
    }

    const std::optional<vn::String> name = context->arguments().value<vn::String>(u8"name");
    if (!name.has_value() || name->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"add_coordinate needs a name"));
    }

    const detail::ParentFrame parent =
      detail::parentFrameOf(*document->workcell(), context->arguments().value<vn::String>(u8"parent"));
    if (!parent.reason.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, parent.reason);
    }

    const vn::appfw::CommandResult created = detail::commandResultOf(document->applyStructureEdit(
      [&](vn::robotics::workcell::Workcell& cell) { return robotstudio::kit::addCoordinate(cell, *name, parent.frame); }));
    if (!created.succeeded()) {
        co_return created;
    }

    // Selecting what was just created is what makes the other panels show it; the coordinate is now the workcell's.
    if (auto* view = dynamic_cast<SceneRenderView*>(context->target().view); view != nullptr) {
        if (auto* object = document->workcell()->findObject(*name); object != nullptr) {
            view->selectObject(object);
        }
    }

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio
