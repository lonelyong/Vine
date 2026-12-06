#include "ReloadDocumentCommand.hpp"

#include <memory>
#include <utility>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>

#include "DeviceDocument.hpp"
#include "RobotDocumentSupport.hpp"
#include "SceneDocument.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(ReloadDocumentCommand, vn::appfw::Command)

vn::String ReloadDocumentCommand::group() const
{
    return vn::appfw::translate("robotstudio", "Document");
}

vn::String ReloadDocumentCommand::description() const
{
    return vn::appfw::translate("robotstudio", "Reload the current document from its source");
}

vn::appfw::CommandRequirements ReloadDocumentCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(DeviceDocument::kTypeId), vn::String(SceneDocument::kTypeId) };
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> ReloadDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* document = context != nullptr ? context->target().document : nullptr;
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("robotstudio", "No document is open"));
    }

    const vn::appfw::DocumentSource source = document->source();
    if (!source.valid() || source.scheme != vn::String(u8"file")) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("robotstudio", "The document has no source to reload from"));
    }

    const std::filesystem::path path = pathOf(source);

    if (document->typeId() == vn::String(DeviceDocument::kTypeId)) {
        auto* device_document = dynamic_cast<DeviceDocument*>(document);
        if (device_document == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                               vn::appfw::translate("robotstudio", "The device document is not usable"));
        }

        robotstudio::kit::DeviceRead read = robotstudio::kit::readDeviceFile(path);
        if (read.device == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, read.reason);
        }
        device_document->adoptSourceDevice(std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device)));
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    if (document->typeId() == vn::String(SceneDocument::kTypeId)) {
        auto* scene_document = dynamic_cast<SceneDocument*>(document);
        if (scene_document == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                               vn::appfw::translate("robotstudio", "The scene document is not usable"));
        }

        robotstudio::kit::WorkcellRead read = robotstudio::kit::readWorkcellFile(path);
        if (read.workcell == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, read.reason);
        }
        scene_document->adoptSourceWorkcell(std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(read.workcell)));
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                       vn::appfw::translate("robotstudio", "This document type cannot be reloaded"));
}

} // namespace robotstudio
