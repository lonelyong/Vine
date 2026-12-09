#include "SetHomeCommand.hpp"

#include <optional>
#include <utility>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "EditSupport.hpp"
#include "SceneEditSupport.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(SetHomeCommand, vn::appfw::Command)

vn::String SetHomeCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Scene");
}

vn::String SetHomeCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Store the current joint values of a device as its home configuration");
}

vn::appfw::CommandRequirements SetHomeCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(WorkcellDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SetHomeCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter device;
    device.name        = u8"device";
    device.kind        = CommandParameterKind::String;
    device.description = vn::appfw::translate(u8"robotstudio", u8"Device whose home is stored; empty uses the selected motion device");

    set.parameters = { device };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> SetHomeCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    WorkcellDocument* document = detail::sceneDocumentOf(context);
    if (document == nullptr || document->workcell() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"The current document is not a scene"));
    }

    const std::optional<vn::String> argument = context->arguments().value<vn::String>(u8"device");
    auto* object = detail::sceneObjectOf(context, *document->workcell(), argument);
    auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(object);
    if (motion == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate(u8"robotstudio", u8"Select a motion device to set as home"));
    }

    // The home is what the scene stores now: read the live configuration and write it as the home.
    const vn::robotics::kinematics::Q q = motion->getQ(document->state());
    co_return detail::commandResultOf(document->applyContentEdit(
      [motion, q](vn::robotics::workcell::Workcell&) { return robotstudio::kit::setHome(*motion, q); }));
}

} // namespace robotstudio
