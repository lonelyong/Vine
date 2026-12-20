#include "RoboticsDocumentTypes.hpp"

#include <memory>
#include <optional>
#include <utility>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/DeviceKinds.hpp>

#include "DeviceDocument.hpp"
#include "DocumentOpeners.hpp"
#include "DocumentPayloads.hpp"
#include "WorkcellDocument.hpp"

#include "commands/CreateDocumentSupport.hpp"

namespace robotstudio
{

void installRobotStudioDocumentTypes(vn::appfw::DocumentManager& documents)
{
    vn::appfw::DocumentTypeRegistration device;
    device.type_id      = DeviceDocument::kTypeId;
    device.display_name = vn::appfw::translate(u8"robotstudio", u8"Device");
    device.description  = vn::appfw::translate(u8"robotstudio", u8"One robot device definition");
    // A NEW device definition states its KIND, and the kit's catalogue is the one table that says which kinds exist
    // and how each one is built. The declaration travels with the type, so the shell's `open_document`, the product's
    // `create_device` and a script are checked by one rule (2.23).
    device.creation = detail::deviceCreationParameters();
    device.create   = [](const vn::appfw::CommandArguments& values) -> std::unique_ptr<vn::appfw::Document> {
        const std::optional<vn::String>         kind_id = values.value<vn::String>(u8"kind");
        const kit::DeviceKindInfo* kind = kind_id.has_value() ? kit::findDeviceKind(*kind_id) : nullptr;
        if (kind == nullptr) {
            // The manager checked the value against the declaration; only a catalogue edit can get here.
            return nullptr;
        }

        const vn::String title = detail::deviceUntitledName(kind->id);
        std::unique_ptr<vn::robotics::workcell::Device> device_definition = kind->create(title);
        if (device_definition == nullptr) {
            return nullptr;
        }
        return std::make_unique<DeviceDocument>(title, vn::appfw::DocumentSource{}, std::shared_ptr<vn::robotics::workcell::Device>(std::move(device_definition)));
    };
    documents.registerType(device);

    vn::appfw::DocumentTypeRegistration scene;
    scene.type_id      = WorkcellDocument::kTypeId;
    scene.display_name = vn::appfw::translate(u8"robotstudio", u8"Scene");
    scene.description  = vn::appfw::translate(u8"robotstudio", u8"One workcell of devices and rigid objects");
    // A NEW scene is an empty workcell, named so a save into a package has a name to write; its creation declares no
    // choice, because a scene starts empty and grows through its own edits (2.24).
    scene.create = [](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        const vn::String name = vn::appfw::translate(u8"robotstudio", u8"Untitled scene");
        auto             cell = std::make_shared<vn::robotics::workcell::Workcell>();
        cell->setName(name);
        return std::make_unique<WorkcellDocument>(name, vn::appfw::DocumentSource{}, std::move(cell));
    };
    documents.registerType(scene);
}

void installRobotStudioOpeners(vn::appfw::DocumentManager& documents)
{
    documents.registerOpener<DeviceFilePayload>({
      .type_id       = vn::String(DeviceDocument::kTypeId),
      .open          = [](const DeviceFilePayload& payload) -> std::unique_ptr<vn::appfw::Document> { return openDeviceFilePayload(payload); },
      .source_scheme = u8"file",
    });
    documents.registerOpener<LoadedDevicePayload>({
      .type_id = vn::String(DeviceDocument::kTypeId),
      .open    = [](const LoadedDevicePayload& payload) -> std::unique_ptr<vn::appfw::Document> { return openLoadedDevicePayload(payload); },
    });

    documents.registerOpener<WorkcellFilePayload>({
      .type_id       = vn::String(WorkcellDocument::kTypeId),
      .open          = [](const WorkcellFilePayload& payload) -> std::unique_ptr<vn::appfw::Document> { return openWorkcellFilePayload(payload); },
      .source_scheme = u8"file",
    });
    documents.registerOpener<LoadedWorkcellPayload>({
      .type_id = vn::String(WorkcellDocument::kTypeId),
      .open    = [](const LoadedWorkcellPayload& payload) -> std::unique_ptr<vn::appfw::Document> { return openLoadedWorkcellPayload(payload); },
    });
}

} // namespace robotstudio
