#include "DocumentOpeners.hpp"

#include <memory>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>

#include "DeviceDocument.hpp"
#include "WorkcellDocument.hpp"

namespace robotstudio
{

namespace
{

/// The display name one file gives a document: its file name.
vn::String displayNameOf(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.filename().string().c_str());
}

} // namespace

vn::appfw::Document* openDeviceFilePayload(const DeviceFilePayload& payload)
{
    robotstudio::kit::DeviceReadResult read = robotstudio::kit::readDeviceFile(payload.path);
    if (read.device == nullptr) {
        VN_LOGW("robotstudio: could not open a device: {}", read.reason.as_std_str());
        return nullptr;
    }
    return new DeviceDocument(displayNameOf(payload.path), vn::appfw::fileSource(payload.path),
                              std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device)));
}

vn::appfw::Document* openLoadedDevicePayload(const LoadedDevicePayload& payload)
{
    if (payload.device == nullptr) {
        return nullptr;
    }
    return new DeviceDocument(payload.display_name, payload.source, payload.device);
}

vn::appfw::Document* openWorkcellFilePayload(const WorkcellFilePayload& payload)
{
    robotstudio::kit::WorkcellReadResult read = robotstudio::kit::readWorkcellFile(payload.path);
    if (read.workcell == nullptr) {
        VN_LOGW("robotstudio: could not open a workcell: {}", read.reason.as_std_str());
        return nullptr;
    }
    return new WorkcellDocument(displayNameOf(payload.path), vn::appfw::fileSource(payload.path),
                                std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(read.workcell)));
}

vn::appfw::Document* openLoadedWorkcellPayload(const LoadedWorkcellPayload& payload)
{
    if (payload.workcell == nullptr) {
        return nullptr;
    }
    return new WorkcellDocument(payload.display_name, payload.source, payload.workcell);
}

} // namespace robotstudio
