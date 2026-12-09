#include "RenameObjectCommand.hpp"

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

VN_OBJECT_META_IMPL(RenameObjectCommand, vn::appfw::Command)

vn::String RenameObjectCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Scene");
}

vn::String RenameObjectCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Rename an object of the scene");
}

vn::appfw::CommandRequirements RenameObjectCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(WorkcellDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> RenameObjectCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter object;
    object.name         = u8"object";
    object.kind         = CommandParameterKind::String;
    object.names_object = true;
    object.description  = vn::appfw::translate(u8"robotstudio", u8"Object to rename; empty uses the selected object");

    CommandParameter name;
    name.name        = u8"name";
    name.kind        = CommandParameterKind::String;
    name.position    = 0;
    name.required    = true;
    name.label       = vn::appfw::translate(u8"robotstudio", u8"New name");
    name.description = vn::appfw::translate(u8"robotstudio", u8"New name of the object");

    set.parameters = { object, name };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> RenameObjectCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    WorkcellDocument* document = detail::sceneDocumentOf(context);
    if (document == nullptr || document->workcell() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a scene"));
    }

    const std::optional<vn::String> name = context->arguments().value<vn::String>(u8"name");
    if (!name.has_value() || name->empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate(u8"robotstudio", u8"rename_object needs a new object name"));
    }

    auto* object = detail::sceneObjectOf(context, *document->workcell(), context->arguments().value<vn::String>(u8"object"));
    if (object == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a scene object to rename"));
    }

    co_return detail::commandResultOf(
      document->applyContentEdit([&](vn::robotics::workcell::Workcell& cell) { return robotstudio::kit::renameObject(cell, *object, *name); }));
}

} // namespace robotstudio
