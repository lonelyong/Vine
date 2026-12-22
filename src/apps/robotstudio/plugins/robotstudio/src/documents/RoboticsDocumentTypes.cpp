#include "RoboticsDocumentTypes.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include <QFile>
#include <QString>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/DeviceKinds.hpp>
#include <robotstudio/kit/Load.hpp>

#include "DeviceDocument.hpp"
#include "DocumentOpeners.hpp"
#include "DocumentPayloads.hpp"
#include "WorkcellDocument.hpp"

#include "commands/CreateDocumentSupport.hpp"

namespace robotstudio
{

namespace
{

/**
 * @brief The text of one of this product's resource SVG files (a document type's inline-SVG icon).
 *
 * @param path Qt resource path.
 * @return The SVG text, or an empty string when the resource is missing.
 */
vn::String resourceSvg(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray bytes = file.readAll();
    return vn::String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/**
 * @brief The display name a file gives a robot document: its file name.
 */
vn::String displayNameOf(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.filename().string().c_str());
}

} // namespace

void installRobotStudioDocumentTypes(vn::appfw::DocumentManager& documents)
{
    vn::appfw::DocumentTypeRegistration device;
    device.type_id       = DeviceDocument::kTypeId;
    device.display_name  = vn::appfw::translate(u8"robotstudio", u8"Device");
    device.description   = vn::appfw::translate(u8"robotstudio", u8"One robot device definition");
    device.icon          = resourceSvg(QStringLiteral(":/robotstudio/icons/device.svg"));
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
    // The type's content payload: a format's write receives this (never the DeviceDocument). `LoadedDevicePayload` is
    // the one value the format's read returns and the writer reads back (appfw-document-model.md 2.12).
    device.content = [](const vn::appfw::Document& document) -> std::unique_ptr<vn::Object> {
        const auto* device_document = dynamic_cast<const DeviceDocument*>(&document);
        if (device_document == nullptr || device_document->device() == nullptr) {
            return nullptr;
        }
        auto payload          = std::make_unique<LoadedDevicePayload>();
        payload->display_name = document.title();
        payload->source       = document.source();
        payload->device       = device_document->sharedDevice();
        return payload;
    };
    documents.registerType(device);

    vn::appfw::DocumentTypeRegistration scene;
    scene.type_id       = WorkcellDocument::kTypeId;
    scene.display_name  = vn::appfw::translate(u8"robotstudio", u8"Scene");
    scene.description   = vn::appfw::translate(u8"robotstudio", u8"One workcell of devices and rigid objects");
    scene.icon          = resourceSvg(QStringLiteral(":/robotstudio/icons/workcell.svg"));
    // A NEW scene is an empty workcell, named so a save into a package has a name to write; its creation declares no
    // choice, because a scene starts empty and grows through its own edits (2.24).
    scene.create = [](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        const vn::String name = vn::appfw::translate(u8"robotstudio", u8"Untitled scene");
        auto             cell = std::make_shared<vn::robotics::workcell::Workcell>();
        cell->setName(name);
        return std::make_unique<WorkcellDocument>(name, vn::appfw::DocumentSource{}, std::move(cell));
    };
    // The scene counterpart of the device's content callback.
    scene.content = [](const vn::appfw::Document& document) -> std::unique_ptr<vn::Object> {
        const auto* workcell_document = dynamic_cast<const WorkcellDocument*>(&document);
        if (workcell_document == nullptr || workcell_document->workcell() == nullptr) {
            return nullptr;
        }
        auto payload          = std::make_unique<LoadedWorkcellPayload>();
        payload->display_name = document.title();
        payload->source       = document.source();
        payload->workcell     = workcell_document->sharedWorkcell();
        return payload;
    };
    documents.registerType(scene);

    // The two formats, registered through the one format registry: read -> the Loaded...Payload opener; write -> the
    // kit's package writer over the content payload. A format reaches the shell's open flow, the Open/Save pages and
    // the save-as flow without a product command (`appfw-document-model.md` 2.12).
    vn::appfw::DocumentFormatRegistration device_format;
    device_format.type_id    = DeviceDocument::kTypeId;
    device_format.name       = u8"rsdev";
    device_format.extensions = kit::deviceExtensions();
    device_format.read       = [](const vn::appfw::DocumentSource& source, vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
        if (!source.valid() || source.scheme != u8"file") {
            VN_LOGW("robotstudio: the device format reads file: sources only");
            return nullptr;
        }
        const std::filesystem::path        path = vn::appfw::fileSourcePath(source);
        robotstudio::kit::DeviceReadResult read = robotstudio::kit::readDeviceFile(path, std::move(progress));
        if (read.device == nullptr) {
            VN_LOGW("robotstudio: could not open a device: {}", read.reason.as_std_str());
            return nullptr;
        }
        auto payload          = std::make_unique<LoadedDevicePayload>();
        payload->display_name = displayNameOf(path);
        payload->source       = source;
        payload->device       = std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device));
        return payload;
    };
    device_format.write = [](const vn::Object& content, const vn::appfw::DocumentSource& source) -> bool {
        const auto* payload = vn::obj_cast<LoadedDevicePayload>(&content);
        if (payload == nullptr || payload->device == nullptr || !source.valid() || source.scheme != u8"file") {
            return false;
        }
        const robotstudio::kit::SaveResult result = robotstudio::kit::saveDeviceFile(*payload->device, vn::appfw::fileSourcePath(source));
        if (!result.ok) {
            VN_LOGW("robotstudio: saving the device failed: {}", result.reason.as_std_str());
            return false;
        }
        return true;
    };
    if (!documents.registerFormat(device_format)) {
        VN_LOGW("robotstudio: the 'rsdev' format for 'device' was not registered");
    }

    vn::appfw::DocumentFormatRegistration scene_format;
    scene_format.type_id    = WorkcellDocument::kTypeId;
    scene_format.name       = u8"rscell";
    scene_format.extensions = kit::workcellExtensions();
    scene_format.read       = [](const vn::appfw::DocumentSource& source, vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
        if (!source.valid() || source.scheme != u8"file") {
            VN_LOGW("robotstudio: the workcell format reads file: sources only");
            return nullptr;
        }
        const std::filesystem::path          path = vn::appfw::fileSourcePath(source);
        robotstudio::kit::WorkcellReadResult read = robotstudio::kit::readWorkcellFile(path, std::move(progress));
        if (read.workcell == nullptr) {
            VN_LOGW("robotstudio: could not open a workcell: {}", read.reason.as_std_str());
            return nullptr;
        }
        auto payload          = std::make_unique<LoadedWorkcellPayload>();
        payload->display_name = displayNameOf(path);
        payload->source       = source;
        payload->workcell     = std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(read.workcell));
        return payload;
    };
    scene_format.write = [](const vn::Object& content, const vn::appfw::DocumentSource& source) -> bool {
        const auto* payload = vn::obj_cast<LoadedWorkcellPayload>(&content);
        if (payload == nullptr || payload->workcell == nullptr || !source.valid() || source.scheme != u8"file") {
            return false;
        }
        const robotstudio::kit::SaveResult result = robotstudio::kit::saveWorkcellFile(*payload->workcell, vn::appfw::fileSourcePath(source));
        if (!result.ok) {
            VN_LOGW("robotstudio: saving the workcell failed: {}", result.reason.as_std_str());
            return false;
        }
        return true;
    };
    if (!documents.registerFormat(scene_format)) {
        VN_LOGW("robotstudio: the 'rscell' format for 'scene' was not registered");
    }
}

void installRobotStudioOpeners(vn::appfw::DocumentManager& documents)
{
    documents.registerOpener<DeviceFilePayload>({
      .type_id = vn::String(DeviceDocument::kTypeId),
      .open    = [](const DeviceFilePayload& payload) -> std::unique_ptr<vn::appfw::Document> { return openDeviceFilePayload(payload); },
    });
    documents.registerOpener<LoadedDevicePayload>({
      .type_id = vn::String(DeviceDocument::kTypeId),
      .open    = [](const LoadedDevicePayload& payload) -> std::unique_ptr<vn::appfw::Document> { return openLoadedDevicePayload(payload); },
    });

    documents.registerOpener<WorkcellFilePayload>({
      .type_id = vn::String(WorkcellDocument::kTypeId),
      .open    = [](const WorkcellFilePayload& payload) -> std::unique_ptr<vn::appfw::Document> { return openWorkcellFilePayload(payload); },
    });
    documents.registerOpener<LoadedWorkcellPayload>({
      .type_id = vn::String(WorkcellDocument::kTypeId),
      .open    = [](const LoadedWorkcellPayload& payload) -> std::unique_ptr<vn::appfw::Document> { return openLoadedWorkcellPayload(payload); },
    });
}

} // namespace robotstudio
