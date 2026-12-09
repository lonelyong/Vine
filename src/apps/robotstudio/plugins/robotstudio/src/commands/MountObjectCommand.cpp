#include "MountObjectCommand.hpp"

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

VN_OBJECT_META_IMPL(MountObjectCommand, vn::appfw::Command)

vn::String MountObjectCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Scene");
}

vn::String MountObjectCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Mount an object on another object's frame");
}

vn::appfw::CommandRequirements MountObjectCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(WorkcellDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> MountObjectCommand::parameterSets() const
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
    object.description  = vn::appfw::translate(u8"robotstudio", u8"Object to move; empty uses the selected object");

    CommandParameter parent;
    parent.name         = u8"parent";
    parent.kind         = CommandParameterKind::String;
    parent.names_object = true;
    parent.description  = vn::appfw::translate(u8"robotstudio", u8"Object to mount on; empty mounts on the world frame");

    set.parameters = { object, parent };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> MountObjectCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    WorkcellDocument* document = detail::sceneDocumentOf(context);
    if (document == nullptr || document->workcell() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a scene"));
    }

    auto* object = detail::sceneObjectOf(context, *document->workcell(), context->arguments().value<vn::String>(u8"object"));
    if (object == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a scene object to mount"));
    }

    const detail::ParentFrame parent =
      detail::parentFrameOf(*document->workcell(), context->arguments().value<vn::String>(u8"parent"));
    if (!parent.reason.empty()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, parent.reason);
    }

    co_return detail::commandResultOf(
      document->applyStructureEdit([&](vn::robotics::workcell::Workcell& cell) { return robotstudio::kit::mountObject(cell, *object, parent.frame); }));
}

} // namespace robotstudio
