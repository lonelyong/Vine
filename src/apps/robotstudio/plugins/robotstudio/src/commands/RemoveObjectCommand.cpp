#include "RemoveObjectCommand.hpp"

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

VN_OBJECT_META_IMPL(RemoveObjectCommand, vn::appfw::Command)

vn::String RemoveObjectCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Scene");
}

vn::String RemoveObjectCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Remove an object from the scene");
}

vn::appfw::CommandRequirements RemoveObjectCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(WorkcellDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> RemoveObjectCommand::parameterSets() const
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
    object.position     = 0;
    object.names_object = true;
    object.description  = vn::appfw::translate(u8"robotstudio", u8"Object to remove; empty uses the selected object");

    set.parameters = { object };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> RemoveObjectCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    WorkcellDocument* document = detail::sceneDocumentOf(context);
    if (document == nullptr || document->workcell() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a scene"));
    }

    auto* object = detail::sceneObjectOf(context, *document->workcell(), context->arguments().value<vn::String>(u8"object"));
    if (object == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a scene object to remove"));
    }

    // The name travels, not the pointer: the edit destroys the object it names, and a captured pointer would be the
    // panel's stale row after the call (`P6`).
    const vn::String name = object->name();
    co_return detail::commandResultOf(
      document->applyStructureEdit([&](vn::robotics::workcell::Workcell& cell) { return robotstudio::kit::removeObject(cell, name); }));
}

} // namespace robotstudio
